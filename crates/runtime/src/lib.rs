//! One-shot handoff of the configuration and enrollment files to PAM. Neither root PAM's opener nor
//! the helper parses file contents.
//!
//! A message is exactly one packet, then EOF before the deadline. Anything else is an error.
#![forbid(unsafe_code)]

mod verdict;
pub use verdict::{Verdict, VerdictSocket};

use howdy_next_files::{ConfigFile, EnrollmentFile, UserName};
use rustix::{
    event::{PollFd, PollFlags, Timespec, poll},
    io::{Errno, FdFlags, fcntl_getfd},
    net::{
        AddressFamily, RecvAncillaryBuffer, RecvAncillaryMessage, RecvFlags, ReturnFlags,
        SendAncillaryBuffer, SendAncillaryMessage, SendFlags, SocketFlags, SocketType, getpeername,
        recvmsg, sendmsg, socketpair, sockopt,
    },
};
use std::{
    ffi::CStr,
    io::{self, IoSlice, IoSliceMut},
    mem::MaybeUninit,
    os::fd::{AsFd, AsRawFd, BorrowedFd, OwnedFd, RawFd},
    sync::atomic::{AtomicBool, Ordering},
    time::Instant,
};

/// Where PAM installs a child's socket: the helper's channel or the worker's verdict socket.
pub const SOCKET_FD: RawFd = 3;
/// The helper command that PAM runs, followed by the account name.
pub const OPEN_COMMAND: &CStr = c"open";
/// Where PAM installs the worker's files, next to its verdict socket.
pub const CONFIG_FD: RawFd = 4;
pub const ENROLLMENT_FD: RawFd = 5;
/// The worker's only argument.
pub const COMPARE_ARGUMENT: &CStr = c"--compare";

#[derive(Debug)]
pub enum Enrollment {
    Ready(EnrollmentFile),
    Missing,
    InvalidUser,
    InvalidStorage(io::Error),
}

#[derive(Debug)]
pub struct RuntimeFiles {
    pub config: ConfigFile,
    pub enrollment: Enrollment,
}

impl RuntimeFiles {
    /// Open the installed configuration first. Only root PAM may supply an invalid account.
    ///
    /// # Errors
    /// A configuration open error prevents enrollment lookup and helper publication.
    pub fn open(user: Option<&UserName>) -> io::Result<Self> {
        Self::open_with(ConfigFile::open(), user, EnrollmentFile::open)
    }

    fn open_with(
        config: io::Result<ConfigFile>,
        user: Option<&UserName>,
        lookup: impl FnOnce(&UserName) -> io::Result<EnrollmentFile>,
    ) -> io::Result<Self> {
        let config =
            config.map_err(|e| io::Error::new(e.kind(), format!("open config.toml: {e}")))?;
        let enrollment = user.map_or(Enrollment::InvalidUser, |user| match lookup(user) {
            Ok(file) => Enrollment::Ready(file),
            Err(e) if e.kind() == io::ErrorKind::NotFound => Enrollment::Missing,
            Err(e) => Enrollment::InvalidStorage(io::Error::new(
                e.kind(),
                format!("open enrollment {}: {e}", user.filename()),
            )),
        });
        Ok(Self { config, enrollment })
    }
}

#[derive(Debug)]
pub struct HelperChannel(OwnedFd);

impl HelperChannel {
    /// Pin the helper's already duplicated socket before opening runtime files.
    ///
    /// # Errors
    /// Reject anything except a connected close-on-exec Unix sequenced-packet socket.
    pub fn adopt(fd: OwnedFd) -> io::Result<Self> {
        connected(&fd)?;
        Ok(Self(fd))
    }

    /// Send exactly one result for the account authorized by the helper.
    ///
    /// # Errors
    /// Returns an error if configuration is unavailable or publication fails.
    pub fn send_for(self, user: &UserName, diagnostic: impl FnOnce(&io::Error)) -> io::Result<()> {
        self.publish(RuntimeFiles::open(Some(user)), diagnostic)
    }

    fn publish(
        self,
        opened: io::Result<RuntimeFiles>,
        diagnostic: impl FnOnce(&io::Error),
    ) -> io::Result<()> {
        let files = opened?;
        let config = files.config.as_fd();
        match files.enrollment {
            Enrollment::Ready(file) => send(&self.0, b"DR", &[config, file.as_fd()]),
            Enrollment::Missing => send(&self.0, b"DM", &[config]),
            Enrollment::InvalidStorage(error) => {
                // The cause stays in privileged logs, even if publication fails.
                diagnostic(&error);
                send(&self.0, b"DI", &[config])
            }
            Enrollment::InvalidUser => Err(invalid()),
        }
        .map_err(|e| io::Error::new(e.kind(), format!("send runtime descriptors: {e}")))
    }
}

fn connected(fd: &OwnedFd) -> io::Result<()> {
    if !fcntl_getfd(fd)?.contains(FdFlags::CLOEXEC)
        || sockopt::socket_domain(fd)? != AddressFamily::UNIX
        || sockopt::socket_type(fd)? != SocketType::SEQPACKET
        || getpeername(fd)?.is_none()
    {
        return Err(invalid());
    }
    Ok(())
}

fn send(socket: &OwnedFd, bytes: &[u8], files: &[BorrowedFd<'_>]) -> io::Result<()> {
    let mut space = [MaybeUninit::uninit(); rustix::cmsg_space!(ScmRights(2))];
    let mut control = SendAncillaryBuffer::new(&mut space);
    if !control.push(SendAncillaryMessage::ScmRights(files)) {
        return Err(invalid());
    }
    let n = rustix::io::retry_on_intr(|| {
        sendmsg(
            socket,
            &[IoSlice::new(bytes)],
            &mut control,
            SendFlags::NOSIGNAL | SendFlags::DONTWAIT,
        )
    })?;
    if n != bytes.len() {
        return Err(io::ErrorKind::WriteZero.into());
    }
    Ok(())
}

enum Record {
    Files(u8, Vec<OwnedFd>),
    Verdict(Verdict),
}

#[derive(Debug)]
pub struct Receiver(OwnedFd);

impl Receiver {
    /// Return a private receiver and the peer to install on descriptor 3 at exec.
    ///
    /// # Errors
    /// Fails if either endpoint cannot be secured or moved above standard I/O.
    pub fn pair() -> io::Result<(Self, OwnedFd)> {
        let (parent, child) = socketpair(
            AddressFamily::UNIX,
            SocketType::SEQPACKET,
            SocketFlags::CLOEXEC,
            None,
        )?;
        // Even a zero-byte packet gets credentials, unlike EOF.
        // These distinguish records, not identities; the private socket is the capability.
        sockopt::set_socket_passcred(&parent, true)?;
        // Reserve SOCKET_FD for the child's dup2 even if the host closed standard streams.
        let relocate = |fd: OwnedFd| {
            if fd.as_raw_fd() <= SOCKET_FD {
                rustix::io::fcntl_dupfd_cloexec(fd, SOCKET_FD + 1)
            } else {
                Ok(fd)
            }
        };
        Ok((Self(relocate(parent)?), relocate(child)?))
    }

    /// Require exactly one response and EOF before the caller's monotonic deadline.
    ///
    /// # Errors
    /// Reject missing, surplus, truncated or inconsistent data and untrusted handles.
    pub fn receive(self, deadline: Instant) -> io::Result<RuntimeFiles> {
        let (state, mut files) = self.packet(deadline)?.ok_or_else(invalid)?;
        let config = ConfigFile::adopt(files.remove(0))?;
        let enrollment = match (state, files.pop()) {
            (b'R', Some(file)) => Enrollment::Ready(EnrollmentFile::adopt(file)?),
            (b'M', None) => Enrollment::Missing,
            (b'I', None) => Enrollment::InvalidStorage(io::Error::other(
                "helper reported invalid enrollment storage",
            )),
            _ => return Err(invalid()),
        };
        if self.record(deadline, None)?.is_some() {
            return Err(invalid());
        }
        remaining(deadline)?;
        Ok(RuntimeFiles { config, enrollment })
    }

    fn packet(&self, deadline: Instant) -> io::Result<Option<(u8, Vec<OwnedFd>)>> {
        match self.record(deadline, None)? {
            Some(Record::Files(kind, files)) => Ok(Some((kind, files))),
            Some(Record::Verdict(_)) => Err(invalid()),
            None => Ok(None),
        }
    }

    fn record(
        &self,
        deadline: Instant,
        cancelled: Option<&AtomicBool>,
    ) -> io::Result<Option<Record>> {
        loop {
            let mut fds = [PollFd::new(&self.0, PollFlags::IN)];
            let mut interval = remaining(deadline)?;
            if let Some(flag) = cancelled {
                if flag.load(Ordering::Acquire) {
                    return Err(Errno::CANCELED.into());
                }
                interval = interval.min(Timespec {
                    tv_sec: 0,
                    tv_nsec: 50_000_000,
                });
            }
            match poll(&mut fds, Some(&interval)) {
                Ok(0) | Err(Errno::INTR) => continue,
                Err(error) => return Err(error.into()),
                Ok(_) => (),
            }
            if fds[0]
                .revents()
                .intersects(PollFlags::ERR | PollFlags::NVAL)
            {
                return Err(invalid());
            }
            let mut payload = [0; 2];
            let mut space =
                [MaybeUninit::uninit(); rustix::cmsg_space!(ScmRights(2), ScmCredentials(1))];
            let mut control = RecvAncillaryBuffer::new(&mut space);
            let msg = match recvmsg(
                &self.0,
                &mut [IoSliceMut::new(&mut payload)],
                &mut control,
                RecvFlags::CMSG_CLOEXEC | RecvFlags::DONTWAIT,
            ) {
                Ok(msg) => msg,
                Err(Errno::AGAIN | Errno::INTR) => continue,
                Err(error) => return Err(error.into()),
            };
            if msg
                .flags
                .intersects(ReturnFlags::TRUNC | ReturnFlags::CTRUNC)
            {
                return Err(invalid());
            }
            let mut credentials = false;
            let mut rights = None;
            for cmsg in control.drain() {
                match cmsg {
                    RecvAncillaryMessage::ScmCredentials(_) if !credentials => credentials = true,
                    RecvAncillaryMessage::ScmRights(files) if rights.is_none() => {
                        rights = Some(files.collect::<Vec<_>>());
                    }
                    _ => return Err(invalid()),
                }
            }
            if msg.bytes == 0 && !credentials && rights.is_none() {
                return Ok(None);
            }
            if !credentials || msg.bytes == 0 {
                return Err(invalid());
            }
            return match (&payload[..msg.bytes], rights) {
                ([code], None) => Ok(Some(Record::Verdict(Verdict::try_from(*code)?))),
                ([b'D', kind], Some(files))
                    if matches!((*kind, files.len()), (b'R', 2) | (b'M' | b'I', 1)) =>
                {
                    Ok(Some(Record::Files(*kind, files)))
                }
                _ => Err(invalid()),
            };
        }
    }
}

fn remaining(deadline: Instant) -> io::Result<Timespec> {
    let left = deadline
        .checked_duration_since(Instant::now())
        .filter(|t| !t.is_zero())
        .ok_or(io::ErrorKind::TimedOut)?;
    left.try_into()
        .map_err(|_| io::ErrorKind::InvalidInput.into())
}

fn invalid() -> io::Error {
    io::Error::new(
        io::ErrorKind::InvalidData,
        "invalid runtime descriptor message or channel",
    )
}

#[cfg(test)]
mod tests;
