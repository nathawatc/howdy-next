//! Stop tracing, limit resources and drop privileges for good.
//!
//! The worker checks for a tracer before and after the credential change. It cannot notice a tracer
//! that detached earlier or that runs outside its PID namespace.

use std::{
    ffi::CStr,
    fs::File,
    io::{self, Read},
    mem::MaybeUninit,
    ptr,
    time::Duration,
};

use nix::{
    errno::Errno,
    unistd::{
        Gid, ROOT, ResGid, ResUid, Uid, getgroups, getresgid, getresuid, setgroups, setresgid,
        setresuid, setuid,
    },
};
use rustix::{
    fs::{Mode, OFlags, PROC_SUPER_MAGIC, fstatfs, open},
    process::{
        DumpableBehavior, Resource, Rlimit, dumpable_behavior, set_dumpable_behavior, setrlimit,
    },
    thread::{
        CapabilitiesSecureBits as SecureBits, CapabilitySet, CapabilitySets, capabilities,
        capabilities_secure_bits, clear_ambient_capability_set, no_new_privs, set_capabilities,
        set_no_new_privs,
    },
};

const MAX_STATUS: usize = 64 * 1024;

pub fn protect() -> io::Result<()> {
    set_dumpable_behavior(DumpableBehavior::NotDumpable)?;
    if dumpable_behavior()? != DumpableBehavior::NotDumpable {
        return Err(io::Error::other("compare is still dumpable"));
    }

    // Ptrace is per task. Require the caller to be the only
    // task in the same procfs snapshot that reports its tracer.
    let fd = open(
        "/proc/thread-self/status",
        OFlags::RDONLY | OFlags::NOFOLLOW | OFlags::NOCTTY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    if fstatfs(&fd)?.f_type != PROC_SUPER_MAGIC {
        return Err(io::Error::other("expected procfs task status"));
    }
    check_status(File::from(fd))
}

fn check_status(reader: impl Read) -> io::Result<()> {
    let mut status = Vec::new();
    reader
        .take(MAX_STATUS as u64 + 1)
        .read_to_end(&mut status)?;
    if status.len() > MAX_STATUS {
        return Err(io::Error::other("oversized task status"));
    }
    let field_is = |name: &[u8], digit: u8| {
        let mut fields = status
            .split(|&byte| byte == b'\n')
            .filter_map(|line| line.strip_prefix(name));
        matches!(fields.next(), Some([space @ .., last])
            if *last == digit && space.iter().all(|byte| matches!(byte, b' ' | b'\t')))
            && fields.next().is_none()
    };
    if !field_is(b"Threads:", b'1') || !field_is(b"TracerPid:", b'0') {
        return Err(io::Error::other(
            "cannot verify a single untraced compare task",
        ));
    }
    Ok(())
}

pub fn limits(timeout: Duration, threads: u64) -> io::Result<()> {
    set_no_new_privs(true)?;
    if !no_new_privs()? {
        return Err(io::Error::other("compare lacks no_new_privs"));
    }
    for (resource, soft, hard, minimum) in policies(timeout, threads) {
        let inherited = inherited_limit(resource)?;
        let target = clamp_limit(inherited, soft, hard, minimum)?;
        setrlimit(resource, target)?;
    }
    Ok(())
}

fn policies(timeout: Duration, threads: u64) -> [(Resource, u64, u64, u64); 4] {
    const GIB: u64 = 1 << 30;
    // Every inference thread can be busy for the whole scan.
    let seconds = timeout.as_secs().max(10).saturating_mul(threads);
    let cpu = |margin| seconds.saturating_add(margin).min(u64::MAX - 1);
    [
        (Resource::Cpu, cpu(5), cpu(10), 0),
        (Resource::Nofile, 32, 32, 16),
        (Resource::Core, 0, 0, 0),
        (Resource::As, 5 * GIB / 2, 5 * GIB / 2, 2 * GIB),
    ]
}

#[expect(
    unsafe_code,
    reason = "rustix getrlimit assumes inspection cannot fail"
)]
fn inherited_limit(resource: Resource) -> io::Result<libc::rlimit> {
    let mut limit = libc::rlimit {
        rlim_cur: 0,
        rlim_max: 0,
    };
    // SAFETY: Resource has Linux RLIMIT_* discriminants and limit is writable.
    if unsafe { libc::getrlimit(resource as _, &raw mut limit) } != 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(limit)
}

fn clamp_limit(inherited: libc::rlimit, soft: u64, hard: u64, minimum: u64) -> io::Result<Rlimit> {
    let maximum = hard.min(inherited.rlim_max);
    let current = soft.min(inherited.rlim_cur).min(maximum);
    if current < minimum {
        return Err(io::Error::other(
            "inherited resource limit below compare minimum",
        ));
    }
    Ok(Rlimit {
        current: Some(current),
        maximum: Some(maximum),
    })
}

const EMPTY_CAPS: CapabilitySets = CapabilitySets {
    effective: CapabilitySet::empty(),
    permitted: CapabilitySet::empty(),
    inheritable: CapabilitySet::empty(),
};

pub fn drop_privileges() -> io::Result<()> {
    let users = getresuid().unwrap_or_else(|_| fatal());
    let groups = getresgid().unwrap_or_else(|_| fatal());
    let target = if users.effective.is_root() {
        Some(nobody()?)
    } else {
        let caller = (users.effective, groups.effective);
        if !ids_match(caller, users, groups, filesystem_ids())
            || !capabilities(None).is_ok_and(unprivileged)
        {
            fatal();
        }
        None
    };

    guarded_transition(protect, || commit_credentials(target))
}

fn guarded_transition(
    mut guard: impl FnMut() -> io::Result<()>,
    change: impl FnOnce() -> io::Result<()>,
) -> io::Result<()> {
    // NSS can start threads. Credential changes reset dumpability, and clearing
    // it again cannot detach a tracer that attached during the change.
    guard()?;
    change()?;
    guard()
}

fn commit_credentials(target: Option<(Uid, Gid)>) -> io::Result<()> {
    let ambient = clear_ambient_capability_set();
    // Only the root path may change supplementary groups.
    if let Some((uid, gid)) = target {
        ambient?;
        if setgroups(&[]).is_err()
            || setresgid(gid, gid, gid).is_err()
            || setresuid(uid, uid, uid).is_err()
        {
            fatal();
        }
    } else if ambient.is_err() {
        fatal();
    }
    if set_capabilities(None, EMPTY_CAPS).is_err() || capabilities(None) != Ok(EMPTY_CAPS) {
        fatal();
    }
    if let Some(account) = target {
        let users = getresuid().unwrap_or_else(|_| fatal());
        let groups = getresgid().unwrap_or_else(|_| fatal());
        if !ids_match(account, users, groups, filesystem_ids())
            || !getgroups().is_ok_and(|groups| groups.is_empty())
        {
            fatal();
        }
    }
    if setuid(ROOT) != Err(Errno::EPERM) {
        fatal();
    }
    Ok(())
}

const fn unprivileged(caps: CapabilitySets) -> bool {
    // Waylock can pass inheritable-only bits. They must still be cleared above.
    caps.effective.is_empty() && caps.permitted.is_empty()
}

const fn valid_id(id: u32) -> bool {
    id != 0 && id != u32::MAX
}

fn ids_match(expected: (Uid, Gid), users: ResUid, groups: ResGid, fs: (Uid, Gid)) -> bool {
    let (uid, gid) = expected;
    valid_id(uid.as_raw())
        && valid_id(gid.as_raw())
        && [users.real, users.effective, users.saved, fs.0] == [uid; 4]
        && [groups.real, groups.effective, groups.saved, fs.1] == [gid; 4]
}

#[expect(unsafe_code, reason = "Linux filesystem ID queries")]
fn filesystem_ids() -> (Uid, Gid) {
    // SAFETY: -1 cannot be installed; Linux returns the previous IDs as signed ints.
    unsafe {
        (
            Uid::from_raw(libc::setfsuid(u32::MAX).cast_unsigned()),
            Gid::from_raw(libc::setfsgid(u32::MAX).cast_unsigned()),
        )
    }
}

#[expect(unsafe_code, reason = "bound the NSS record to 64 KiB")]
fn nobody() -> io::Result<(Uid, Gid)> {
    let mut record = MaybeUninit::<libc::passwd>::uninit();
    let mut buffer = vec![0_u8; 64 * 1024];
    let mut result = ptr::null_mut();
    // SAFETY: both outputs and the entire scratch buffer remain live through the lookup.
    let error = unsafe {
        libc::getpwnam_r(
            c"nobody".as_ptr(),
            record.as_mut_ptr(),
            buffer.as_mut_ptr().cast(),
            buffer.len(),
            &raw mut result,
        )
    };
    if error != 0 {
        return Err(io::Error::from_raw_os_error(error));
    }
    if result != record.as_mut_ptr() {
        return Err(io::Error::other("nobody account not found"));
    }
    // SAFETY: success with a matching result initializes the caller's record.
    let entry = unsafe { record.assume_init() };
    if entry.pw_name.is_null() {
        return Err(io::Error::other("missing nobody account name"));
    }
    // SAFETY: getpwnam_r returned a C string backed by the still-live buffer.
    let name = unsafe { CStr::from_ptr(entry.pw_name) };
    drop_target(
        name,
        entry.pw_uid,
        entry.pw_gid,
        capabilities_secure_bits()?,
    )
}

fn drop_target(name: &CStr, uid: u32, gid: u32, bits: SecureBits) -> io::Result<(Uid, Gid)> {
    if name != c"nobody" || !valid_id(uid) || !valid_id(gid) {
        return Err(io::Error::other("invalid nobody identity"));
    }
    if bits.intersects(SecureBits::KEEP_CAPS | SecureBits::NO_SETUID_FIXUP) {
        return Err(io::Error::other("unsafe securebits for credential drop"));
    }
    Ok((Uid::from_raw(uid), Gid::from_raw(gid)))
}

#[expect(
    unsafe_code,
    reason = "never unwind or run exit handlers with uncertain credentials"
)]
fn fatal() -> ! {
    // SAFETY: _exit takes only the compare abort status and never returns.
    unsafe { libc::_exit(howdy_next_runtime::Verdict::Abort as i32) }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct FailedRead;

    impl Read for FailedRead {
        fn read(&mut self, _: &mut [u8]) -> io::Result<usize> {
            Err(io::Error::from_raw_os_error(libc::EIO))
        }
    }

    #[test]
    fn requires_one_untraced_task_and_a_complete_bounded_read() {
        let valid = b"Name:\t\xff\nTracerPid:\t0\nThreads: 1\n";
        check_status(valid.as_slice()).unwrap();
        for invalid in [
            b"".as_slice(),
            b"TracerPid:\t0\n",
            b"Threads:\t1\n",
            b"Threads: 2\nTracerPid: 0\n",
            b"Threads: 1\nTracerPid: 42\n",
            b"Threads: 1\nTracerPid: -1\n",
            b"Threads: 1\nTracerPid: 0x\n",
            b"Threads: 1\nXTracerPid: 0\n",
            b"Threads: 1\nTracerPid: 0\nTracerPid: 1\n",
            b"Threads: 1\nThreads: 1\nTracerPid: 0\n",
        ] {
            assert!(check_status(invalid).is_err(), "{invalid:?}");
        }
        let error = check_status(valid.as_slice().chain(FailedRead)).unwrap_err();
        assert_eq!(error.raw_os_error(), Some(libc::EIO));

        let mut full = valid.to_vec();
        full.resize(MAX_STATUS, b'x');
        check_status(full.as_slice()).unwrap();
        full.push(b'x');
        assert!(check_status(full.as_slice()).is_err());
    }

    #[test]
    fn limits_are_finite_and_never_raise_inherited_values() {
        let gib = 1 << 30;
        let defaults = policies(Duration::from_secs(4), 4);
        assert_eq!(
            defaults,
            [
                (Resource::Cpu, 45, 50, 0),
                (Resource::Nofile, 32, 32, 16),
                (Resource::Core, 0, 0, 0),
                (Resource::As, 5 * gib / 2, 5 * gib / 2, 2 * gib),
            ]
        );
        assert_eq!(
            policies(Duration::from_secs(300), 8)[0],
            (Resource::Cpu, 2405, 2410, 0)
        );
        let finite = u64::MAX - 1;
        assert_eq!(
            policies(Duration::MAX, 1)[0],
            (Resource::Cpu, finite, finite, 0)
        );
        for (_, soft, hard, minimum) in defaults {
            let clamp = |rlim_cur, rlim_max| {
                clamp_limit(libc::rlimit { rlim_cur, rlim_max }, soft, hard, minimum)
            };
            let limit = clamp(libc::RLIM_INFINITY, libc::RLIM_INFINITY).unwrap();
            assert_eq!((limit.current, limit.maximum), (Some(soft), Some(hard)));
            assert_eq!(clamp(minimum, hard).unwrap().current, Some(minimum));
            assert_eq!(clamp(minimum, minimum).unwrap().maximum, Some(minimum));
            if minimum > 0 {
                assert!(clamp(minimum - 1, hard).is_err());
                assert!(clamp(minimum - 1, minimum - 1).is_err());
            }
        }
    }

    #[test]
    fn nobody_requires_exact_non_root_ids_and_safe_securebits() {
        let safe = SecureBits::NO_ROOT;
        assert_eq!(
            drop_target(c"nobody", 99, 98, safe).unwrap(),
            (Uid::from_raw(99), Gid::from_raw(98))
        );
        assert!(drop_target(c"alias", 99, 98, safe).is_err());
        for invalid in [0, u32::MAX] {
            assert!(drop_target(c"nobody", invalid, 98, safe).is_err());
            assert!(drop_target(c"nobody", 99, invalid, safe).is_err());
        }
        for bit in [SecureBits::KEEP_CAPS, SecureBits::NO_SETUID_FIXUP] {
            assert!(drop_target(c"nobody", 99, 98, safe | bit).is_err());
        }
    }

    #[test]
    fn all_identity_slots_must_match_a_non_root_target() {
        let uid = Uid::from_raw(1000);
        let gid = Gid::from_raw(44);
        let users = ResUid {
            real: uid,
            effective: uid,
            saved: uid,
        };
        let groups = ResGid {
            real: gid,
            effective: gid,
            saved: gid,
        };
        let target = (uid, gid);
        assert!(ids_match(target, users, groups, target));
        for id in [0, 1001, u32::MAX] {
            let u = Uid::from_raw(id);
            let g = Gid::from_raw(id);
            for wrong in [
                ResUid { real: u, ..users },
                ResUid {
                    effective: u,
                    ..users
                },
                ResUid { saved: u, ..users },
            ] {
                assert!(!ids_match(target, wrong, groups, target));
            }
            for wrong in [
                ResGid { real: g, ..groups },
                ResGid {
                    effective: g,
                    ..groups
                },
                ResGid { saved: g, ..groups },
            ] {
                assert!(!ids_match(target, users, wrong, target));
            }
            assert!(!ids_match(target, users, groups, (u, gid)));
            assert!(!ids_match(target, users, groups, (uid, g)));
        }
    }

    #[test]
    fn only_inheritable_capabilities_may_arrive_from_non_root_pam() {
        let bit = CapabilitySet::WAKE_ALARM;
        let inherited = CapabilitySets {
            inheritable: bit,
            ..EMPTY_CAPS
        };
        assert!(unprivileged(inherited));
        assert_ne!(inherited, EMPTY_CAPS);
        assert!(!unprivileged(CapabilitySets {
            effective: bit,
            ..EMPTY_CAPS
        }));
        assert!(!unprivileged(CapabilitySets {
            permitted: bit,
            ..EMPTY_CAPS
        }));
    }

    #[test]
    fn a_tracer_attaching_during_the_drop_blocks_lockdown() {
        let dropped = std::cell::Cell::new(false);
        let result = guarded_transition(
            || {
                let pid = u8::from(dropped.get());
                check_status(format!("Threads: 1\nTracerPid: {pid}\n").as_bytes())
            },
            || {
                dropped.set(true);
                Ok(())
            },
        );
        assert!(dropped.get());
        assert!(result.is_err());
    }
}
