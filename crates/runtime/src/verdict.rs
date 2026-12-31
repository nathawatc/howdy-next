use super::{Receiver, Record, connected, invalid, remaining};
use std::{io, os::fd::OwnedFd, time::Instant};

/// The worker's exit code and its single fallback packet have the same representation.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Verdict {
    Match = 0,
    NoModel = 10,
    Timeout = 11,
    Abort = 12,
    TooDark = 13,
    InvalidDevice = 14,
    InvalidStorage = 16,
}

impl TryFrom<u8> for Verdict {
    type Error = io::Error;

    fn try_from(code: u8) -> io::Result<Self> {
        [
            Self::Match,
            Self::NoModel,
            Self::Timeout,
            Self::Abort,
            Self::TooDark,
            Self::InvalidDevice,
            Self::InvalidStorage,
        ]
        .into_iter()
        .find(|v| *v as u8 == code)
        .ok_or_else(invalid)
    }
}

#[derive(Debug)]
pub struct VerdictSocket(OwnedFd);

impl VerdictSocket {
    /// # Errors
    /// Reject an unconnected, inheritable or wrong-kind endpoint.
    pub fn adopt(fd: OwnedFd) -> io::Result<Self> {
        connected(&fd)?;
        rustix::io::ioctl_fionbio(&fd, true)?;
        Ok(Self(fd))
    }

    /// Publish at most once. The exit status remains authoritative on write failure.
    pub fn publish(self, verdict: Verdict) {
        let _ = rustix::io::retry_on_intr(|| rustix::io::write(&self.0, &[verdict as u8]));
    }
}

impl Receiver {
    /// Recover a worker result only when the PAM host collected its exit status.
    ///
    /// A set `cancelled` flag interrupts the wait when the password call returns.
    ///
    /// # Errors
    /// Requires a single known byte without rights, followed by EOF before the deadline.
    pub fn verdict(
        self,
        deadline: Instant,
        cancelled: Option<&std::sync::atomic::AtomicBool>,
    ) -> io::Result<Verdict> {
        let Some(Record::Verdict(verdict)) = self.record(deadline, cancelled)? else {
            return Err(invalid());
        };
        if self.record(deadline, cancelled)?.is_some() {
            return Err(invalid());
        }
        remaining(deadline)?;
        Ok(verdict)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{os::fd::AsFd, time::Duration};

    #[test]
    fn cancellation_after_consuming_the_verdict_interrupts_the_eof_wait() {
        use std::sync::atomic::{AtomicBool, Ordering};
        let (rx, tx) = Receiver::pair().unwrap();
        let observer = rx.0.try_clone().unwrap();
        rustix::io::write(&tx, &[0]).unwrap();
        assert_eq!(rustix::io::ioctl_fionread(&observer).unwrap(), 1);
        let cancelled = AtomicBool::new(false);
        let deadline = Instant::now() + Duration::from_secs(2);
        std::thread::scope(|scope| {
            let wait = scope.spawn(|| rx.verdict(deadline, Some(&cancelled)));
            while rustix::io::ioctl_fionread(&observer).unwrap() != 0 {
                assert!(Instant::now() < deadline);
                std::thread::yield_now();
            }
            cancelled.store(true, Ordering::Release);
            assert_eq!(
                wait.join().unwrap().unwrap_err().raw_os_error(),
                Some(rustix::io::Errno::CANCELED.raw_os_error())
            );
        });
        drop(tx);
    }

    #[test]
    fn publication_does_not_wait_for_a_full_queue() {
        let (_rx, tx) = Receiver::pair().unwrap();
        let socket = VerdictSocket::adopt(tx).unwrap();
        loop {
            match rustix::net::send(&socket.0, &[0], rustix::net::SendFlags::DONTWAIT) {
                Ok(1) => (),
                Err(rustix::io::Errno::AGAIN) => break,
                result => panic!("unexpected send result: {result:?}"),
            }
        }
        assert!(
            rustix::fs::fcntl_getfl(&socket.0)
                .unwrap()
                .contains(rustix::fs::OFlags::NONBLOCK)
        );
        socket.publish(Verdict::Abort);
    }

    #[test]
    fn only_a_single_known_byte_without_rights_and_clean_eof_is_a_verdict() {
        let deadline = || Instant::now() + Duration::from_secs(1);
        for code in 0..=255 {
            let (rx, tx) = Receiver::pair().unwrap();
            rustix::io::write(&tx, &[code]).unwrap();
            drop(tx);
            let status = rx.verdict(deadline(), None);
            if matches!(code, 0 | 10..=14 | 16) {
                assert_eq!(status.unwrap() as u8, code);
            } else {
                assert!(status.is_err());
            }
        }
        for packets in [
            vec![],
            vec![vec![]],
            vec![vec![0, 0]],
            vec![vec![0], vec![]],
            vec![vec![0], vec![0]],
        ] {
            let (rx, tx) = Receiver::pair().unwrap();
            for packet in packets {
                rustix::io::write(&tx, &packet).unwrap();
            }
            drop(tx);
            assert!(rx.verdict(deadline(), None).is_err());
        }
        let (rx, tx) = Receiver::pair().unwrap();
        crate::send(&tx, &[0], &[tx.as_fd()]).unwrap();
        drop(tx);
        assert!(rx.verdict(deadline(), None).is_err());
        let (rx, tx) = Receiver::pair().unwrap();
        VerdictSocket::adopt(tx).unwrap().publish(Verdict::Match);
        assert_eq!(
            rx.verdict(Instant::now(), None).unwrap_err().kind(),
            io::ErrorKind::TimedOut
        );
    }
}
