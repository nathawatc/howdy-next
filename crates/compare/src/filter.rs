//! The syscall filter: only the native ABI, on every thread, with no unfiltered fallback.

use std::io;

use libseccomp::{
    ScmpAction::{Allow, Errno, KillProcess},
    ScmpArgCompare,
    ScmpCompareOp::MaskedEqual,
    ScmpFilterContext, ScmpSyscall,
    error::SeccompError,
};

#[cfg(not(all(
    target_os = "linux",
    target_endian = "little",
    target_pointer_width = "64",
    any(
        target_arch = "x86_64",
        target_arch = "aarch64",
        target_arch = "riscv64"
    )
)))]
compile_error!(
    "the syscall filter supports only 64-bit little-endian x86_64, aarch64 and riscv64 Linux"
);

/// Call after the permanent drop and before starting inference or any threads.
pub fn install() -> io::Result<()> {
    // API level 3 includes both TSYNC and process-wide kill.
    if libseccomp::get_api() < 3 {
        return Err(io::Error::new(
            io::ErrorKind::Unsupported,
            "unsupported seccomp kernel API",
        ));
    }
    if !matches!(rustix::thread::no_new_privs(), Ok(true)) {
        return Err(io::Error::new(
            io::ErrorKind::PermissionDenied,
            "seccomp installation requires verified no_new_privs",
        ));
    }
    build_and_load()
}

fn build_and_load() -> io::Result<()> {
    let filter = build().map_err(|_| io::Error::other("seccomp filter construction failed"))?;
    filter
        .load()
        .map_err(|_| io::Error::other("seccomp filter installation failed"))
}

// Linux consumes only the low 32 bits of prctl options and ioctl requests.
fn low_word(arg: u32, value: impl Into<u64>) -> ScmpArgCompare {
    ScmpArgCompare::new(arg, MaskedEqual(u32::MAX.into()), value.into())
}

fn build() -> Result<ScmpFilterContext, SeccompError> {
    let mut filter = ScmpFilterContext::new(KillProcess)?;
    filter
        .set_act_badarch(KillProcess)?
        .set_ctl_nnp(false)?
        .set_ctl_tsync(true)?;

    for name in [
        "read",
        "write",
        "writev",
        "close",
        #[cfg(target_arch = "x86_64")]
        "poll",
        "ppoll",
        #[cfg(target_arch = "x86_64")]
        "select",
        "pselect6",
        "fcntl",
        "lseek",
        "fstat",
        "newfstatat",
        "mmap",
        "munmap",
        "mprotect",
        "madvise",
        "brk",
        "futex",
        "futex_waitv",
        "sched_yield",
        "sched_getaffinity",
        "nanosleep",
        "clock_nanosleep",
        "clock_gettime",
        "gettimeofday",
        "getpid",
        "gettid",
        "getuid",
        "geteuid",
        "getgid",
        "getegid",
        "rt_sigaction",
        "rt_sigprocmask",
        "rt_sigreturn",
        "sigaltstack",
        "rseq",
        "set_robust_list",
        "getrandom",
        "exit",
        "exit_group",
        "restart_syscall",
    ] {
        filter.add_rule_exact(Allow, ScmpSyscall::from_name(name)?)?;
    }

    // Allocator probes can fall back without opening files or remapping memory.
    for (name, errno) in [
        #[cfg(target_arch = "x86_64")]
        ("open", libc::EACCES),
        ("openat", libc::EACCES),
        ("mremap", libc::ENOMEM),
        // clone3 hides flags behind a pointer. Force pthreads through checked clone.
        ("clone3", libc::ENOSYS),
    ] {
        filter.add_rule_exact(Errno(errno), ScmpSyscall::from_name(name)?)?;
    }
    let thread = u64::from(libc::CLONE_THREAD.cast_unsigned());
    filter.add_rule_conditional_exact(
        Allow,
        ScmpSyscall::from_name("clone")?,
        &[ScmpArgCompare::new(0, MaskedEqual(thread), thread)],
    )?;
    let prctl = ScmpSyscall::from_name("prctl")?;
    for option in [libc::PR_GET_NAME, libc::PR_SET_NAME] {
        filter.add_rule_conditional_exact(Allow, prctl, &[low_word(0, option.cast_unsigned())])?;
    }

    // Only QBUF/DQBUF (88-byte v4l2_buffer on both ABIs), STREAMON and
    // read-only terminal probes may reach inherited descriptors.
    let ioctl = ScmpSyscall::from_name("ioctl")?;
    for request in [
        libc::_IOWR::<[u8; 88]>(u32::from(b'V'), 15),
        libc::_IOWR::<[u8; 88]>(u32::from(b'V'), 17),
        libc::_IOW::<libc::c_int>(u32::from(b'V'), 18),
        libc::TCGETS,
        libc::TCGETS2,
        libc::TIOCGWINSZ,
    ] {
        filter.add_rule_conditional_exact(Allow, ioctl, &[low_word(1, request)])?;
    }
    Ok(filter)
}

#[cfg(test)]
mod tests {
    use std::{env, io, os::unix::process::ExitStatusExt, process::Command, thread};

    use rustix::process::{DumpableBehavior, set_dumpable_behavior};

    use super::install;

    /// Calls that reach other processes, files or the network, or change privileges.
    const DANGEROUS: &[&str] = &[
        "prlimit64",
        "ptrace",
        "process_vm_readv",
        "process_vm_writev",
        "pidfd_getfd",
        "kill",
        "tkill",
        "tgkill",
        "connect",
        "bind",
        "listen",
        "accept4",
        "sendmsg",
        "sendmmsg",
        "recvmsg",
        "openat2",
        "unlinkat",
        "renameat2",
        "linkat",
        "fchmodat",
        "fchownat",
        "mount",
        "bpf",
        "userfaultfd",
        "perf_event_open",
        "io_uring_setup",
        "memfd_create",
        "execveat",
        "unshare",
        "setns",
        "setuid",
        "setresuid",
        "capset",
        "seccomp",
        #[cfg(target_arch = "x86_64")]
        "fork",
        #[cfg(target_arch = "x86_64")]
        "vfork",
        #[cfg(target_arch = "x86_64")]
        "creat",
        #[cfg(target_arch = "x86_64")]
        "unlink",
    ];

    /// A 32-bit call would otherwise reach the kernel under another number.
    #[test]
    fn foreign_calls_are_killed() {
        let filter = super::build().unwrap();
        assert_eq!(filter.get_act_badarch().unwrap(), super::KillProcess);
    }

    #[test]
    fn live_filter() {
        const PROBE: &str = "HOWDY_NEXT_TEST_SECCOMP";
        if let Ok(probe) = env::var(PROBE) {
            set_dumpable_behavior(DumpableBehavior::NotDumpable).unwrap();
            if probe != "no_nnp" {
                rustix::thread::set_no_new_privs(true).unwrap();
            }
            match probe.as_str() {
                "no_nnp" => {
                    let err = install().unwrap_err();
                    assert_eq!(err.kind(), io::ErrorKind::PermissionDenied);
                    assert_eq!(rustix::thread::no_new_privs(), Ok(false));
                }
                "unsupported" => {
                    libseccomp::set_api(2).unwrap();
                    let err = install().unwrap_err();
                    assert_eq!(err.kind(), io::ErrorKind::Unsupported);
                    assert_eq!(err.to_string(), "unsupported seccomp kernel API");
                }
                "construction" => {
                    // Bypass the API preflight to exercise a real TSYNC attribute failure.
                    libseccomp::set_api(1).unwrap();
                    let err = super::build_and_load().unwrap_err();
                    assert_eq!(err.to_string(), "seccomp filter construction failed");
                }
                "tsync" => check_tsync(false),
                "conflict" => check_tsync(true),
                "allowed" => {
                    install().unwrap();
                    check_allowed();
                }
                _ => {
                    install().unwrap();
                    // Startup failure must not count as a successful denial.
                    marker();
                    forbidden(&probe);
                    exit(1);
                }
            }
            marker();
            exit(0);
        }

        let succeeds = [
            "no_nnp",
            "allowed",
            "tsync",
            "conflict",
            "unsupported",
            "construction",
        ];
        let killed = [
            "default",
            "prctl",
            "clone",
            "tty",
            "console",
            "camera",
            "streamoff",
            "send",
            "socket",
            "execve",
        ];
        for probe in succeeds
            .into_iter()
            .chain(killed)
            .chain(DANGEROUS.iter().copied())
        {
            let output = Command::new(env::current_exe().unwrap())
                .args(["--exact", "filter::tests::live_filter", "--nocapture"])
                .env_clear()
                .env(PROBE, probe)
                .output()
                .unwrap();
            assert_eq!(output.stderr, b"!", "{probe}: {output:?}");
            if succeeds.contains(&probe) {
                assert!(output.status.success(), "{probe}: {output:?}");
            } else {
                assert_eq!(
                    output.status.signal(),
                    Some(libc::SIGSYS),
                    "{probe}: {output:?}"
                );
            }
        }
    }

    /// Skip exit handlers, like the worker. A coverage build writes its report in one, and the
    /// filter would kill that: a false failure, or a false pass for a forbidden call.
    #[expect(unsafe_code, reason = "exit without running process cleanup")]
    fn exit(status: i32) -> ! {
        // SAFETY: _exit does not access Rust data or run atexit handlers.
        unsafe { libc::_exit(status) }
    }

    fn marker() {
        assert_eq!(rustix::io::write(io::stderr(), b"!").unwrap(), 1);
    }

    fn check_tsync(conflict: bool) {
        use std::sync::mpsc::channel;

        // A thread created *after* installation would inherit even without TSYNC.
        let (ready, started) = channel();
        let (done, installed) = channel();
        let peer = thread::spawn(move || {
            if conflict {
                // A divergent filter tree must make the caller's TSYNC fail.
                let mut local = super::build().unwrap();
                local.set_ctl_tsync(false).unwrap().load().unwrap();
            }
            ready.send(()).unwrap();
            installed.recv().unwrap();
            check_open_denied();
        });
        started.recv().unwrap();
        let result = install();
        done.send(()).unwrap();
        peer.join().unwrap();
        if conflict {
            assert_eq!(
                result.unwrap_err().to_string(),
                "seccomp filter installation failed"
            );
        } else {
            result.unwrap();
        }
    }

    fn check_open_denied() {
        use rustix::fs::{CWD, Mode, OFlags, openat};
        let err = openat(CWD, c"/dev/null", OFlags::RDONLY, Mode::empty()).unwrap_err();
        assert_eq!(err, rustix::io::Errno::ACCESS);
    }

    #[expect(
        unsafe_code,
        reason = "probe raw syscall results without valid resources"
    )]
    fn check_allowed() {
        check_open_denied();
        thread::spawn(|| {
            rustix::thread::set_name(c"probe").unwrap();
            assert_eq!(rustix::thread::name().unwrap().as_c_str(), c"probe");
        })
        .join()
        .unwrap();
        // SAFETY: null clone_args with zero length and an empty, invalid mapping.
        unsafe {
            assert_eq!(libc::syscall(libc::SYS_clone3, 0, 0), -1);
            assert_eq!(
                io::Error::last_os_error().raw_os_error(),
                Some(libc::ENOSYS)
            );
            assert_eq!(libc::syscall(libc::SYS_mremap, 0, 0, 0, 0), -1);
            assert_eq!(
                io::Error::last_os_error().raw_os_error(),
                Some(libc::ENOMEM)
            );
        }
        for request in [
            0xc058_560f_u64,
            0xc058_5611,
            0x4004_5612,
            // A C int request arrives sign-extended.
            0xffff_ffff_c058_5611,
            0x5401,
            0x802c_542a,
            0x5413,
        ] {
            // SAFETY: fd -1 cannot address a device or terminal.
            let result = unsafe { libc::syscall(libc::SYS_ioctl, -1, request, 0) };
            assert_eq!(result, -1);
            assert_eq!(io::Error::last_os_error().raw_os_error(), Some(libc::EBADF));
        }
    }

    #[expect(
        unsafe_code,
        reason = "exercise forbidden syscall numbers and arguments"
    )]
    fn forbidden(probe: &str) {
        // SAFETY: read-only queries, invalid descriptors, families or paths, a clone the kernel
        // rejects even without the filter (CLONE_SIGHAND requires CLONE_VM), or a fork whose child
        // exits at once.
        unsafe {
            match probe {
                "default" => libc::syscall(libc::SYS_getpgid, 0),
                "prctl" => libc::syscall(libc::SYS_prctl, libc::PR_GET_DUMPABLE, 0, 0, 0, 0),
                "clone" => libc::syscall(libc::SYS_clone, libc::CLONE_SIGHAND, 0, 0, 0, 0),
                "tty" => libc::syscall(libc::SYS_ioctl, -1, libc::TIOCSTI, 0),
                // VT_SETACTIVATE has the type and number of QBUF, without its size and direction.
                "console" => libc::syscall(libc::SYS_ioctl, -1, 0x560f, 0),
                "camera" => libc::syscall(libc::SYS_ioctl, -1, 0x8068_5600_u64, 0),
                "streamoff" => libc::syscall(libc::SYS_ioctl, -1, 0x4004_5613, 0),
                "send" => libc::syscall(libc::SYS_sendto, -1, 0, 0, 0, 0, 0),
                "socket" => libc::syscall(libc::SYS_socket, -1, 0, 0),
                "execve" => libc::syscall(libc::SYS_execve, 0, 0, 0),
                // The other arguments are zero, so no call could do harm without the filter.
                name => {
                    let call = libseccomp::ScmpSyscall::from_name(name).unwrap();
                    libc::syscall(call.as_raw_syscall().into(), -1, 0, 0, 0, 0, 0)
                }
            };
        }
    }
}
