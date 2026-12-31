//! Wait for and signal a child only through the pidfd from its spawn, never through a saved PID,
//! which the host could reap and the kernel reuse. Stop once the child is no longer ours.
#![forbid(unsafe_code)]

use rustix::{
    event::{PollFd, PollFlags, Timespec, poll},
    io::{Errno, fcntl_dupfd_cloexec},
    process::{Signal, WaitId, WaitIdOptions, WaitIdStatus, pidfd_send_signal, waitid},
    thread::{NanosleepRelativeResult, nanosleep},
};
use std::{
    io,
    os::fd::{AsFd, OwnedFd},
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

const GRACE: Duration = Duration::from_millis(500);

pub struct Child(Option<OwnedFd>);

impl Child {
    pub(super) fn track(fd: OwnedFd) -> io::Result<Self> {
        let child = Self::pin(&fd).inspect_err(|_| {
            let _ = stop(&fd);
        })?;
        drop(fd);
        Ok(child)
    }

    fn pin(fd: &OwnedFd) -> io::Result<Self> {
        // Retire the spawn slot before IPC, even when it was a standard stream.
        // Never expose the private duplicate or reconstruct it from a number.
        Ok(Self(Some(fcntl_dupfd_cloexec(fd, 3)?)))
    }

    pub(super) fn compare(fd: OwnedFd) -> io::Result<Self> {
        let mut child = Self::track(fd)?;
        let owned = child.0.as_ref().expect("newly tracked child");
        // WNOWAIT checks the kernel's parent/child relation without taking its status.
        // A helper may have already disappeared; a compare must still be ours here.
        let ownership = rustix::io::retry_on_intr(|| {
            waitid(
                WaitId::PidFd(owned.as_fd()),
                WaitIdOptions::EXITED | WaitIdOptions::NOHANG | WaitIdOptions::NOWAIT,
            )
        });
        if matches!(ownership, Err(Errno::CHILD)) {
            child.0.take();
        }
        ownership?;
        Ok(child)
    }

    pub(super) fn wait(
        mut self,
        deadline: Instant,
        cancelled: Option<&AtomicBool>,
    ) -> io::Result<rustix::io::Result<WaitIdStatus>> {
        let fd = self.0.take().expect("wait consumes the child");
        let result = wait_with(
            &fd,
            deadline,
            cancelled,
            |timeout| poll(&mut [PollFd::new(&fd, PollFlags::IN)], Some(timeout)),
            nanosleep,
        );
        if !matches!(result, Ok(_) | Err(Errno::CHILD)) {
            stop(&fd)?;
        }
        Ok(result)
    }

    pub(super) fn finish(mut self, deadline: Option<Instant>) -> io::Result<()> {
        let fd = self.0.take().expect("finish consumes the child");
        let Some(deadline) = deadline else {
            return stop(&fd);
        };
        match wait_until(&fd, deadline) {
            Ok(status) if status.exit_status() == Some(0) => Ok(()),
            Ok(status) => Err(io::Error::other(format!("abnormal exit: {status:?}"))),
            Err(Errno::CHILD) => Err(io::Error::other("reaped by the host")),
            Err(error) => {
                stop(&fd)?;
                Err(error.into())
            }
        }
    }
}

impl Drop for Child {
    fn drop(&mut self) {
        if let Some(fd) = self.0.take() {
            let _ = stop(&fd);
        }
    }
}

fn check(fd: &OwnedFd) -> rustix::io::Result<Option<WaitIdStatus>> {
    waitid(
        WaitId::PidFd(fd.as_fd()),
        WaitIdOptions::EXITED | WaitIdOptions::NOHANG,
    )
}

fn wait_until(fd: &OwnedFd, deadline: Instant) -> rustix::io::Result<WaitIdStatus> {
    wait_with(
        fd,
        deadline,
        None,
        |timeout| poll(&mut [PollFd::new(fd, PollFlags::IN)], Some(timeout)),
        nanosleep,
    )
}

fn wait_with(
    fd: &OwnedFd,
    deadline: Instant,
    cancelled: Option<&AtomicBool>,
    mut poll_exit: impl FnMut(&Timespec) -> rustix::io::Result<usize>,
    mut pause: impl FnMut(&Timespec) -> NanosleepRelativeResult,
) -> rustix::io::Result<WaitIdStatus> {
    let mut recheck = false;
    loop {
        if cancelled.is_some_and(|flag| flag.load(Ordering::Acquire)) {
            return Err(Errno::CANCELED);
        }
        if Instant::now() >= deadline {
            return Err(Errno::TIMEDOUT);
        }
        match check(fd) {
            Ok(Some(status)) => return Ok(status),
            Ok(None) => (),
            Err(Errno::INTR) => continue,
            Err(e) => return Err(e),
        }
        let left = deadline.saturating_duration_since(Instant::now());
        // Host filters can reject ppoll, and a tracer can keep a readable pidfd
        // uncollectable. Neither condition ends the bounded waitid grace period.
        if recheck {
            let delay = left.min(Duration::from_millis(10));
            if let NanosleepRelativeResult::Err(error) =
                pause(&delay.try_into().map_err(|_| Errno::INVAL)?)
            {
                return Err(error);
            }
        } else {
            let interval = if cancelled.is_some() {
                left.min(Duration::from_millis(50))
            } else {
                left
            };
            recheck = !matches!(
                poll_exit(&interval.try_into().map_err(|_| Errno::INVAL)?),
                Ok(0) | Err(Errno::INTR)
            );
        }
    }
}

fn stop(fd: &OwnedFd) -> io::Result<()> {
    stop_with(fd, |signal| pidfd_send_signal(fd, signal))
}

fn stop_with(
    fd: &OwnedFd,
    mut send: impl FnMut(Signal) -> rustix::io::Result<()>,
) -> io::Result<()> {
    let mut delivery = Ok(());
    for signal in [Signal::TERM, Signal::KILL] {
        if matches!(check(fd), Ok(Some(_)) | Err(Errno::CHILD)) {
            return delivery;
        }
        match send(signal) {
            Err(Errno::SRCH) => return delivery,
            Err(error) => {
                if delivery.is_ok() {
                    delivery = Err(error.into());
                }
                if signal == Signal::TERM {
                    continue;
                }
            }
            Ok(()) => (),
        }
        // Collect natural exits during grace without treating denied signals as delivered.
        match wait_until(fd, Instant::now() + GRACE) {
            Ok(_) | Err(Errno::CHILD) => return delivery,
            Err(error) if signal == Signal::KILL => {
                let collected = final_reap(fd, error);
                return delivery.and(collected);
            }
            Err(_) => (),
        }
    }
    Ok(())
}

fn final_reap(fd: &OwnedFd, error: Errno) -> io::Result<()> {
    // A late wakeup or poll failure can leave an already waitable child.
    match check(fd) {
        Ok(Some(_)) | Err(Errno::CHILD) => Ok(()),
        _ => Err(error.into()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::tests::shell;
    use rustix::io::{dup2, fcntl_getfd};

    #[test]
    fn closing_or_replacing_the_spawn_slot_cannot_redirect_cleanup() {
        let unrelated = shell(c"exec /bin/sleep 30");
        let event = rustix::event::eventfd(0, rustix::event::EventfdFlags::CLOEXEC).unwrap();
        let file: OwnedFd = std::fs::File::open("/dev/null").unwrap().into();
        for replacement in [None, Some(&unrelated), Some(&event), Some(&file)] {
            let mut original = shell(c"exec /bin/sleep 30");
            let observer = original.try_clone().unwrap();
            let child = Child::pin(&original).unwrap();
            if let Some(host) = replacement {
                dup2(host, &mut original).unwrap();
                child.finish(None).unwrap();
                fcntl_getfd(&original).unwrap();
            } else {
                drop(original);
                drop(child);
            }
            assert_eq!(check(&observer).unwrap_err(), Errno::CHILD);
            assert!(check(&unrelated).unwrap().is_none());
        }
        stop(&unrelated).unwrap();
    }

    #[test]
    fn a_child_that_cannot_be_tracked_is_stopped() {
        use rustix::process::{Resource, Rlimit, getrlimit, setrlimit};
        // The descriptor limit applies to the whole process.
        const CHILD: &str = "HOWDY_NEXT_TEST_UNTRACKED";
        if std::env::var_os(CHILD).is_none() {
            let status = std::process::Command::new(std::env::current_exe().unwrap())
                .args([
                    "--exact",
                    "child::tests::a_child_that_cannot_be_tracked_is_stopped",
                ])
                .env(CHILD, "1")
                .status()
                .unwrap();
            assert!(status.success());
            return;
        }
        let fd = shell(c"exec /bin/sleep 30");
        let observer = fd.try_clone().unwrap();
        let limit = getrlimit(Resource::Nofile);
        let none = Rlimit {
            current: Some(0),
            ..limit
        };
        setrlimit(Resource::Nofile, none).unwrap();
        let tracked = Child::track(fd);
        setrlimit(Resource::Nofile, limit).unwrap();
        assert!(tracked.is_err());
        assert_eq!(check(&observer).unwrap_err(), Errno::CHILD);
    }

    #[test]
    fn cancellation_during_a_live_pidfd_poll_interrupts_the_wait() {
        let fd = shell(c"exec /bin/sleep 30");
        let cancelled = AtomicBool::new(false);
        let result = wait_with(
            &fd,
            Instant::now() + Duration::from_secs(2),
            Some(&cancelled),
            |timeout| {
                assert!(timeout.tv_sec == 0 && timeout.tv_nsec <= 50_000_000);
                assert!(!cancelled.swap(true, Ordering::Release));
                poll(&mut [PollFd::new(&fd, PollFlags::IN)], Some(timeout))
            },
            nanosleep,
        );
        stop(&fd).unwrap();
        assert_eq!(result.unwrap_err(), Errno::CANCELED);
        assert_eq!(check(&fd).unwrap_err(), Errno::CHILD);
    }

    #[test]
    fn denied_poll_while_running_preserves_the_reap_window() {
        let fd = shell(c"exec /bin/sleep 30");
        let status = wait_with(
            &fd,
            Instant::now() + GRACE,
            None,
            |_| {
                assert!(check(&fd).unwrap().is_none());
                pidfd_send_signal(&fd, Signal::KILL).unwrap();
                Err(Errno::PERM)
            },
            nanosleep,
        )
        .unwrap();
        assert_eq!(status.terminating_signal(), Some(libc::SIGKILL));
        assert_eq!(check(&fd).unwrap_err(), Errno::CHILD);
    }

    #[test]
    fn denied_poll_and_sleep_do_not_spin() {
        let fd = shell(c"exec /bin/sleep 30");
        let mut pauses = 0;
        let result = wait_with(
            &fd,
            Instant::now() + GRACE,
            None,
            |_| Err(Errno::PERM),
            |delay| {
                pauses += 1;
                if pauses == 1 {
                    NanosleepRelativeResult::Interrupted(*delay)
                } else {
                    NanosleepRelativeResult::Err(Errno::PERM)
                }
            },
        );
        stop(&fd).unwrap();
        assert_eq!(result.unwrap_err(), Errno::PERM);
        assert_eq!(pauses, 2);
    }

    #[test]
    fn final_timeout_or_poll_failure_still_collects_available_status() {
        for error in [Errno::TIMEDOUT, Errno::IO] {
            let fd = shell(c"exit 0");
            waitid(
                WaitId::PidFd(fd.as_fd()),
                WaitIdOptions::EXITED | WaitIdOptions::NOWAIT,
            )
            .unwrap()
            .unwrap();
            final_reap(&fd, error).unwrap();
            assert_eq!(check(&fd).unwrap_err(), Errno::CHILD);
        }
    }

    #[test]
    fn signal_denial_still_collects_a_worker_exiting_during_grace() {
        let (parent, peer) = std::os::unix::net::UnixStream::pair().unwrap();
        let socket = fcntl_dupfd_cloexec(peer, 4).unwrap();
        let fd = crate::spawn::spawn(c"/bin/sh", &[c"-c", c"read -r line <&3"], &socket).unwrap();
        let mut gate = Some(parent);
        let error = stop_with(&fd, |signal| {
            if signal == Signal::KILL {
                drop(gate.take());
            }
            Err(Errno::PERM)
        })
        .unwrap_err();
        assert_eq!(error.raw_os_error(), Some(libc::EPERM));
        assert_eq!(check(&fd).unwrap_err(), Errno::CHILD);
    }

    #[test]
    fn escalation_does_not_erase_a_refused_termination() {
        let fd = shell(c"exec /bin/sleep 30");
        let error = stop_with(&fd, |signal| {
            if signal == Signal::TERM {
                Err(Errno::PERM)
            } else {
                pidfd_send_signal(&fd, signal)
            }
        })
        .unwrap_err();
        assert_eq!(error.raw_os_error(), Some(libc::EPERM));
        assert_eq!(check(&fd).unwrap_err(), Errno::CHILD);
    }

    #[test]
    fn failed_signals_never_enter_a_blocking_wait() {
        for error in [Errno::PERM, Errno::SRCH] {
            let fd = shell(c"exec /bin/sleep 30");
            let mut attempts = Vec::new();
            let result = stop_with(&fd, |signal| {
                attempts.push(signal);
                Err(error)
            });
            stop(&fd).unwrap();
            if error == Errno::SRCH {
                assert!(result.is_ok());
                assert_eq!(attempts, [Signal::TERM]);
            } else {
                assert_eq!(result.unwrap_err().raw_os_error(), Some(libc::EPERM));
                assert_eq!(attempts, [Signal::TERM, Signal::KILL]);
            }
        }
    }
}
