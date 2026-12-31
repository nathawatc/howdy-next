//! A comparison owns both the child and its private, one-shot fallback channel.
//!
//! The exit status decides. Only if the PAM host reaped the child first does the verdict packet count,
//! and only before the deadline.
#![forbid(unsafe_code)]

use crate::{Child, EligibleSession, preflight, spawn};
use howdy_next_config::Config;
use howdy_next_files::above_stdio;
use howdy_next_runtime::{Receiver, Verdict};
use rustix::io::Errno;
use std::{
    io,
    os::{fd::OwnedFd, unix::net::UnixDatagram},
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Outcome {
    Verdict(Verdict),
    Signal(i32),
    Unknown(u8),
}

pub struct Comparison {
    child: Child,
    receiver: Receiver,
    diagnostics: UnixDatagram,
    deadline: Instant,
}

impl Comparison {
    pub fn launch(session: &EligibleSession) -> io::Result<Self> {
        let (receiver, socket) = Receiver::pair()?;
        let (diagnostics, tx) = diagnostics()?;
        preflight(&socket)?;
        let deadline = deadline(&session.config);
        let child = Child::compare(spawn::compare(session, &socket, &tx)?)?;
        Ok(Self {
            child,
            receiver,
            diagnostics,
            deadline,
        })
    }

    pub fn wait(self, log: impl FnMut(&str)) -> Outcome {
        self.wait_until(None, log)
    }

    pub fn wait_until(self, cancelled: Option<&AtomicBool>, mut log: impl FnMut(&str)) -> Outcome {
        let status = self.child.wait(self.deadline, cancelled);
        let mut buffer = [0; 256];
        if let Ok(n) = self.diagnostics.recv(&mut buffer)
            && n > 0
        {
            log(&String::from_utf8_lossy(&buffer[..n]));
        }
        let result = status
            .and_then(|status| resolve(status, self.receiver, self.deadline, cancelled))
            .unwrap_or_else(|error| {
                log(&format!("Cannot collect compare result: {error}"));
                Outcome::Verdict(Verdict::Abort)
            });
        if cancelled.is_some_and(|flag| flag.load(Ordering::Acquire)) {
            Outcome::Verdict(Verdict::Abort)
        } else {
            result
        }
    }
}

/// The worker's private log, read without blocking.
pub fn diagnostics() -> io::Result<(UnixDatagram, OwnedFd)> {
    let (log, tx) = UnixDatagram::pair()?;
    let log = UnixDatagram::from(above_stdio(log.into())?);
    log.set_nonblocking(true)?;
    Ok((log, above_stdio(tx.into())?))
}

/// The scan has its own timeout. Allow three more seconds to start and to report.
fn deadline(config: &Config) -> Instant {
    Instant::now() + Duration::from_secs(3) + config.video.timeout
}

fn resolve(
    status: rustix::io::Result<rustix::process::WaitIdStatus>,
    receiver: Receiver,
    deadline: Instant,
    cancelled: Option<&AtomicBool>,
) -> io::Result<Outcome> {
    let status = match status {
        Err(Errno::TIMEDOUT) => return Ok(Outcome::Verdict(Verdict::Timeout)),
        Err(Errno::CANCELED) if cancelled.is_some_and(|flag| flag.load(Ordering::Acquire)) => {
            return Ok(Outcome::Verdict(Verdict::Abort));
        }
        Err(Errno::CHILD) => {
            return match receiver.verdict(deadline, cancelled) {
                Err(error) if error.kind() == io::ErrorKind::TimedOut => {
                    Ok(Outcome::Verdict(Verdict::Timeout))
                }
                Err(error)
                    if error.raw_os_error() == Some(libc::ECANCELED)
                        && cancelled.is_some_and(|flag| flag.load(Ordering::Acquire)) =>
                {
                    Ok(Outcome::Verdict(Verdict::Abort))
                }
                other => other.map(Outcome::Verdict),
            };
        }
        other => other?,
    };
    if let Some(code) = status.exit_status().and_then(|n| u8::try_from(n).ok()) {
        return Ok(Verdict::try_from(code).map_or(Outcome::Unknown(code), Outcome::Verdict));
    }
    status
        .terminating_signal()
        .map(Outcome::Signal)
        .ok_or_else(|| io::Error::other("unexpected wait status"))
}

#[cfg(test)]
pub fn test_launch(script: &std::ffi::CStr) -> (Comparison, OwnedFd) {
    let (receiver, socket) = Receiver::pair().unwrap();
    let (diagnostics, _) = diagnostics().unwrap();
    let pidfd = spawn::spawn(c"/bin/sh", &[c"-c", script], &socket).unwrap();
    let child = Child::compare(pidfd.try_clone().unwrap()).unwrap();
    (
        Comparison {
            child,
            receiver,
            diagnostics,
            deadline: Instant::now() + Duration::from_secs(3),
        },
        pidfd,
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use rustix::process::{WaitId, WaitIdOptions, waitid};
    use std::{ffi::CStr, os::fd::AsFd};

    fn launch(script: &CStr) -> (Comparison, OwnedFd) {
        test_launch(script)
    }

    fn reap(fd: &OwnedFd) {
        waitid(WaitId::PidFd(fd.as_fd()), WaitIdOptions::EXITED)
            .unwrap()
            .unwrap();
    }

    #[test]
    fn exit_and_signal_override_conflicting_packets() {
        for (script, expected) in [
            (
                c"printf '\\000' >&3; exit 12",
                Outcome::Verdict(Verdict::Abort),
            ),
            (
                c"printf '\\014' >&3; exit 0",
                Outcome::Verdict(Verdict::Match),
            ),
            (c"printf '\\000' >&3; exit 255", Outcome::Unknown(255)),
            (
                c"printf '\\000' >&3; kill -KILL $$",
                Outcome::Signal(libc::SIGKILL),
            ),
        ] {
            let (child, _) = launch(script);
            assert_eq!(child.wait(|s| panic!("{s}")), expected);
        }
    }

    #[test]
    fn the_worker_diagnostic_is_forwarded_as_text() {
        let (mut child, _) = launch(c"exit 14");
        let (diagnostics, tx) = UnixDatagram::pair().unwrap();
        diagnostics.set_nonblocking(true).unwrap();
        child.diagnostics = diagnostics;
        tx.send(b"camera \xff gone").unwrap();
        let mut logs = Vec::new();
        child.wait(|line| logs.push(line.to_owned()));
        assert_eq!(logs, ["camera \u{fffd} gone"]);
    }

    #[test]
    fn only_the_host_reaping_after_ownership_permits_a_single_packet() {
        for (script, expected) in [
            (c"printf '\\000' >&3; exit 11", Verdict::Match),
            (c"exit 0", Verdict::Abort),
            (c"printf '\\000\\000' >&3", Verdict::Abort),
            (c"printf '\\000' >&3; printf '\\000' >&3", Verdict::Abort),
        ] {
            let (child, pidfd) = launch(script);
            reap(&pidfd);
            assert!(Child::compare(pidfd).is_err());
            assert_eq!(child.wait(|_| {}), Outcome::Verdict(expected));
        }
    }

    #[test]
    fn a_longer_scan_gets_a_later_deadline() {
        for seconds in [1, 4, 300] {
            let limit = Duration::from_secs(seconds + 3);
            let earliest = Instant::now() + limit;
            let config = Config::parse(format!("video.timeout = {seconds}").as_bytes()).unwrap();
            let actual = deadline(&config);
            assert!(
                (earliest..=Instant::now() + limit).contains(&actual),
                "{seconds}"
            );
        }
    }

    #[test]
    fn missing_eof_after_host_reaping_counts_as_a_timeout() {
        let (rx, socket) = Receiver::pair().unwrap();
        rustix::io::write(&socket, &[0]).unwrap();
        let deadline = Instant::now() + Duration::from_millis(20);
        assert_eq!(
            resolve(Err(Errno::CHILD), rx, deadline, None).unwrap(),
            Outcome::Verdict(Verdict::Timeout)
        );
        drop(socket);
    }

    #[test]
    fn cancellation_wins_over_live_and_reaped_comparisons() {
        for reaped in [false, true] {
            let (job, fd) = launch(if reaped {
                c"printf '\\000' >&3"
            } else {
                c"exec /bin/sleep 30"
            });
            if reaped {
                reap(&fd);
            }
            assert_eq!(
                job.wait_until(Some(&AtomicBool::new(true)), |s| panic!("{s}")),
                Outcome::Verdict(Verdict::Abort)
            );
            assert_eq!(
                waitid(
                    WaitId::PidFd(fd.as_fd()),
                    WaitIdOptions::EXITED | WaitIdOptions::NOHANG
                )
                .unwrap_err(),
                Errno::CHILD
            );
        }
    }

    #[test]
    fn deadline_beats_exit_verdict_and_running_worker() {
        for reaped in [false, true] {
            let (mut child, pidfd) = launch(c"printf '\\000' >&3");
            if reaped {
                reap(&pidfd);
            }
            child.deadline = Instant::now();
            assert_eq!(child.wait(|_| {}), Outcome::Verdict(Verdict::Timeout));
        }
        let (mut child, pidfd) = launch(c"exec /bin/sleep 30");
        child.deadline = Instant::now() + Duration::from_millis(20);
        assert_eq!(child.wait(|_| {}), Outcome::Verdict(Verdict::Timeout));
        assert_eq!(
            waitid(
                WaitId::PidFd(pidfd.as_fd()),
                WaitIdOptions::EXITED | WaitIdOptions::NOHANG
            )
            .unwrap_err(),
            Errno::CHILD
        );
    }

    #[test]
    fn past_deadline_does_not_mask_wait_errors_or_collected_exit_statuses() {
        let (rx, _socket) = Receiver::pair().unwrap();
        let err = resolve(Err(Errno::PERM), rx, Instant::now(), None).unwrap_err();
        assert_eq!(err.raw_os_error(), Some(libc::EPERM));

        let (rx, socket) = Receiver::pair().unwrap();
        let pidfd = spawn::spawn(c"/bin/sh", &[c"-c", c"exit 13"], &socket).unwrap();
        drop(socket);
        let status = waitid(WaitId::PidFd(pidfd.as_fd()), WaitIdOptions::EXITED)
            .unwrap()
            .unwrap();
        assert_eq!(
            resolve(Ok(status), rx, Instant::now(), None).unwrap(),
            Outcome::Verdict(Verdict::TooDark)
        );
    }
}
