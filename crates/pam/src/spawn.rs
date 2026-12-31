//! Start the helper and the worker with a pidfd from the same call.
//!
//! This needs `pidfd_spawn` from glibc 2.40, or a 2.39 build that fixes a descriptor leak:
//! <https://sourceware.org/bugzilla/show_bug.cgi?id=31695>.

use howdy_next_files::COMPARE;
use howdy_next_runtime::{COMPARE_ARGUMENT, CONFIG_FD, ENROLLMENT_FD, SOCKET_FD};
use std::ffi::{CStr, c_char, c_int};
use std::io;
use std::mem::MaybeUninit;
use std::os::fd::{AsFd, AsRawFd, BorrowedFd, FromRawFd, OwnedFd};
use std::ptr;

#[derive(Clone, Copy)]
enum Channels<'a> {
    Helper(BorrowedFd<'a>),
    Compare {
        diagnostic: BorrowedFd<'a>,
        verdict: BorrowedFd<'a>,
        config: BorrowedFd<'a>,
        enrollment: BorrowedFd<'a>,
    },
}

// glibc 2.39 <bits/spawn_ext.h>; not exposed by libc 0.2.192.
#[expect(unsafe_code, reason = "bind the glibc pidfd-returning spawn ABI")]
unsafe extern "C" {
    fn pidfd_spawn(
        pidfd: *mut c_int,
        path: *const c_char,
        actions: *const libc::posix_spawn_file_actions_t,
        attr: *const libc::posix_spawnattr_t,
        argv: *const *mut c_char,
        envp: *const *mut c_char,
    ) -> c_int;
}

fn check(code: c_int) -> io::Result<()> {
    if code == 0 {
        Ok(())
    } else {
        Err(io::Error::from_raw_os_error(code))
    }
}

struct Actions(libc::posix_spawn_file_actions_t);

impl Drop for Actions {
    #[expect(unsafe_code, reason = "release glibc file-action storage")]
    fn drop(&mut self) {
        // SAFETY: Actions owns one successfully initialized, not yet destroyed action list.
        unsafe { libc::posix_spawn_file_actions_destroy(&raw mut self.0) };
    }
}

pub fn spawn(path: &CStr, arguments: &[&CStr], socket: &OwnedFd) -> io::Result<OwnedFd> {
    launch(path, arguments, Channels::Helper(socket.as_fd()))
}

pub fn compare(
    session: &crate::EligibleSession,
    verdict: &OwnedFd,
    diagnostic: &OwnedFd,
) -> io::Result<OwnedFd> {
    launch(
        COMPARE,
        &[COMPARE_ARGUMENT],
        Channels::Compare {
            diagnostic: diagnostic.as_fd(),
            verdict: verdict.as_fd(),
            config: session.config_file.as_fd(),
            enrollment: session.enrollment.as_fd(),
        },
    )
}

#[expect(
    unsafe_code,
    reason = "configure glibc file actions and acquire the child pidfd"
)]
fn launch(path: &CStr, arguments: &[&CStr], channels: Channels<'_>) -> io::Result<OwnedFd> {
    let slots: &[(c_int, BorrowedFd<'_>)] = match channels {
        Channels::Helper(socket) => &[(SOCKET_FD, socket)],
        Channels::Compare {
            diagnostic,
            verdict,
            config,
            enrollment,
        } => &[
            (libc::STDERR_FILENO, diagnostic),
            (SOCKET_FD, verdict),
            (CONFIG_FD, config),
            (ENROLLMENT_FD, enrollment),
        ],
    };
    let close_from = slots.iter().map(|(fd, _)| fd + 1).max().unwrap_or(0);
    let mut copies = Vec::new();
    let argv: Vec<_> = std::iter::once(path)
        .chain(arguments.iter().copied())
        .map(|arg| arg.as_ptr().cast_mut())
        .chain(std::iter::once(ptr::null_mut()))
        .collect();

    // glibc need not initialize the reserved integer fields in the action list.
    let mut storage = MaybeUninit::zeroed();
    // SAFETY: init writes to aligned storage; only success permits taking ownership.
    let mut actions = unsafe {
        check(libc::posix_spawn_file_actions_init(storage.as_mut_ptr()))?;
        Actions(storage.assume_init())
    };
    let mut pidfd = -1;
    // SAFETY: actions is initialized and exclusively borrowed; all source descriptors and
    // C strings stay live across spawn. glibc only reads the null-terminated argv/envp.
    unsafe {
        for fd in 0..close_from {
            if let Some((_, source)) = slots.iter().find(|(slot, _)| *slot == fd) {
                // A prior open or dup2 in the child could overwrite a low source, even stdio.
                let raw = if source.as_raw_fd() < close_from {
                    copies
                        .push_mut(rustix::io::fcntl_dupfd_cloexec(source, close_from)?)
                        .as_raw_fd()
                } else {
                    source.as_raw_fd()
                };
                check(libc::posix_spawn_file_actions_adddup2(
                    &raw mut actions.0,
                    raw,
                    fd,
                ))?;
            } else {
                check(libc::posix_spawn_file_actions_addopen(
                    &raw mut actions.0,
                    fd,
                    c"/dev/null".as_ptr(),
                    if fd == 0 {
                        libc::O_RDONLY
                    } else {
                        libc::O_WRONLY
                    },
                    0,
                ))?;
            }
        }
        check(libc::posix_spawn_file_actions_addclosefrom_np(
            &raw mut actions.0,
            close_from,
        ))?;
        check(pidfd_spawn(
            &raw mut pidfd,
            path.as_ptr(),
            &raw const actions.0,
            ptr::null(),
            argv.as_ptr(),
            [ptr::null_mut()].as_ptr(),
        ))?;
        // Successful pidfd_spawn transfers a fresh CLOEXEC pidfd, including when numbered 0..=3.
        Ok(OwnedFd::from_raw_fd(pidfd))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use rustix::io::{FdFlags, fcntl_dupfd_cloexec, fcntl_getfd, fcntl_setfd};
    use std::{
        fs::File,
        os::unix::net::UnixDatagram,
        process::Command,
        time::{Duration, Instant},
    };

    fn expect_success(pidfd: OwnedFd) {
        crate::Child::track(pidfd)
            .unwrap()
            .finish(Some(Instant::now() + Duration::from_secs(3)))
            .unwrap();
    }

    #[test]
    fn helper_environment_is_empty() {
        // Open environ in the shell, not in the subshell about to exec grep.
        expect_success(crate::tests::shell(
            c"{ /usr/bin/grep -aq .; test $? -eq 1; } < /proc/self/environ",
        ));
    }

    #[test]
    fn compare_remaps_low_sources_and_seals_the_environment() {
        const HOST: &str = "HOWDY_NEXT_TEST_SPAWN_HOST";
        if std::env::var_os(HOST).is_none() {
            let status = Command::new("/bin/sh")
                .args(["-c", "exec \"$0\" --exact \"$1\" 3<&- 4<&- 5<&- 6<&-"])
                .arg(std::env::current_exe().unwrap())
                .arg("spawn::tests::compare_remaps_low_sources_and_seals_the_environment")
                .env_clear()
                .env(HOST, "1")
                .env("RTEN_NUM_THREADS", "99")
                .status()
                .unwrap();
            assert!(status.success());
            return;
        }

        // Reverse the config and verdict slots, then try both closed and reused stdin.
        let config = File::open("/dev/zero").unwrap();
        let (verdict, result) = UnixDatagram::pair().unwrap();
        assert_eq!((config.as_raw_fd(), verdict.as_raw_fd()), (3, 4));
        let unrelated = fcntl_dupfd_cloexec(&config, 6).unwrap();
        assert_eq!(unrelated.as_raw_fd(), 6);
        fcntl_setfd(&unrelated, FdFlags::empty()).unwrap();
        let (diagnostic, log) = UnixDatagram::pair().unwrap();
        result.set_nonblocking(true).unwrap();
        log.set_nonblocking(true).unwrap();
        // Open environ in the shell, not in the subshell about to exec cat.
        let script = c"test /proc/self/fd/0 -ef /dev/null && test /proc/self/fd/1 -ef /dev/null && \
                       test /proc/self/fd/4 -ef /dev/zero && test /proc/self/fd/5 -ef /dev/full && \
                       test ! -e /proc/self/fd/6 && { /usr/bin/cat >&2 && printf D >&2 && printf V >&3; } < /proc/self/environ";
        let high = File::open("/dev/full").unwrap();
        #[expect(unsafe_code, reason = "simulate a PAM host with closed stdin")]
        // SAFETY: this isolated test process has no reader or owned handle for stdin.
        unsafe {
            rustix::io::close(0);
        }
        let check_launch = |enrollment: &File| {
            let pidfd = launch(
                c"/bin/sh",
                &[c"-c", script],
                Channels::Compare {
                    diagnostic: diagnostic.as_fd(),
                    verdict: verdict.as_fd(),
                    config: config.as_fd(),
                    enrollment: enrollment.as_fd(),
                },
            )
            .unwrap();
            expect_success(pidfd);
            let mut buf = [0; 256];
            let n = result.recv(&mut buf).unwrap();
            assert_eq!(&buf[..n], b"V");
            let n = log.recv(&mut buf).unwrap();
            assert_eq!(&buf[..n], b"D", "the environment must be empty");
            assert!(fcntl_getfd(&unrelated).unwrap().is_empty());
        };
        check_launch(&high);
        let low = File::open("/dev/full").unwrap();
        assert_eq!(low.as_raw_fd(), 0);
        check_launch(&low);
    }
}
