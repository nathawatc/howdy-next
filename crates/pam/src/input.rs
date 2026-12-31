//! Enter-only virtual input for the PAM prompt workaround.

use std::{
    io,
    os::fd::{AsFd, OwnedFd},
};

use howdy_next_files::{above_stdio, trusted_directory};
use input_linux::{
    EventKind, EventTime, InputId, Key, KeyEvent, KeyState, SynchronizeEvent, UInputHandle, sys,
};
use rustix::fs::{FileType, Mode, OFlags, fstat, makedev, openat};

// Linux registers uinput as MISC_MAJOR (10), UINPUT_MINOR (223).
const UINPUT_MAJOR: u32 = 10;
const UINPUT_MINOR: u32 = 223;

/// Owns a virtual keyboard whose only key is Enter.
#[derive(Debug)]
pub struct Submitter {
    fd: Option<OwnedFd>,
}

impl Submitter {
    /// Open and configure the host's uinput node without following symlinks.
    ///
    /// # Errors
    /// Returns an error if the node cannot be opened or the device cannot be created.
    pub fn open() -> io::Result<Self> {
        let dev = trusted_directory(&["dev"])?;
        let fd = above_stdio(openat(
            &dev,
            "uinput",
            OFlags::RDWR | OFlags::NOCTTY | OFlags::NONBLOCK | OFlags::CLOEXEC | OFlags::NOFOLLOW,
            Mode::empty(),
        )?)?;
        let stat = fstat(&fd)?;
        if FileType::from_raw_mode(stat.st_mode) != FileType::CharacterDevice
            || stat.st_rdev != makedev(UINPUT_MAJOR, UINPUT_MINOR)
        {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "/dev/uinput is not the uinput character device",
            ));
        }

        let device = UInputHandle::new(fd.as_fd());
        device.set_evbit(EventKind::Key)?;
        device.set_keybit(Key::Enter)?;
        device.create(
            &InputId {
                bustype: sys::BUS_VIRTUAL,
                vendor: 0,
                product: 0,
                version: 0,
            },
            b"Howdy virtual keyboard",
            0,
            &[],
        )?;
        Ok(Self { fd: Some(fd) })
    }

    #[cfg(test)]
    pub(crate) const fn from_fd(fd: OwnedFd) -> Self {
        Self { fd: Some(fd) }
    }

    /// Send one Enter press and release to the focused input consumer.
    ///
    /// # Errors
    /// A failed write retires the device, including after a partial keypress.
    pub fn submit(&mut self) -> io::Result<()> {
        let fd = self
            .fd
            .as_ref()
            .ok_or_else(|| io::Error::from_raw_os_error(libc::ENODEV))?;
        let device = UInputHandle::new(fd.as_fd());
        let result = send_enter(|event| device.write(std::slice::from_ref(event)));
        if result.is_err() {
            self.destroy();
        }
        result
    }

    fn destroy(&mut self) {
        if let Some(fd) = self.fd.take() {
            // Destroy even if a forked host child still holds a copy of the fd.
            let _ = UInputHandle::new(fd).dev_destroy();
        }
    }
}

impl Drop for Submitter {
    fn drop(&mut self) {
        self.destroy();
    }
}

fn send_enter(mut write: impl FnMut(&sys::input_event) -> io::Result<usize>) -> io::Result<()> {
    let time = EventTime::new(0, 0);
    let sync = SynchronizeEvent::report(time).into_event().into_raw();
    let events = [
        KeyEvent::new(time, Key::Enter, KeyState::pressed(true))
            .into_event()
            .into_raw(),
        sync,
        KeyEvent::new(time, Key::Enter, KeyState::pressed(false))
            .into_event()
            .into_raw(),
        sync,
    ];
    for event in &events {
        loop {
            match write(event) {
                Ok(1) => break,
                // input-linux reports whole records; any partial record counts as zero.
                Ok(_) => {
                    return Err(io::Error::new(
                        io::ErrorKind::WriteZero,
                        "incomplete uinput event write",
                    ));
                }
                Err(err) if err.kind() == io::ErrorKind::Interrupted => (),
                Err(err) => return Err(err),
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fields(event: &sys::input_event) -> (i32, i32, i32) {
        (i32::from(event.type_), i32::from(event.code), event.value)
    }

    #[test]
    fn sends_only_enter_and_retries_the_interrupted_record() {
        const DOWN: (i32, i32, i32) = (sys::EV_KEY, sys::KEY_ENTER, 1);
        const UP: (i32, i32, i32) = (sys::EV_KEY, sys::KEY_ENTER, 0);
        const SYNC: (i32, i32, i32) = (sys::EV_SYN, sys::SYN_REPORT, 0);
        fn assert_send<T: Send>() {}
        assert_send::<Submitter>();

        let mut attempts = Vec::new();
        send_enter(|event| {
            attempts.push(fields(event));
            if attempts.len() == 2 {
                Err(io::ErrorKind::Interrupted.into())
            } else {
                Ok(1)
            }
        })
        .unwrap();
        assert_eq!(attempts, [DOWN, SYNC, SYNC, UP, SYNC]);
    }

    #[test]
    fn stops_after_short_write_or_non_interrupted_error() {
        for errno in [None, Some(libc::EAGAIN), Some(libc::EIO)] {
            let failure = errno.map_or(Ok(0), |code| Err(io::Error::from_raw_os_error(code)));
            let mut writes = [Ok(1), Ok(1), failure].into_iter();
            let err =
                send_enter(|_| writes.next().expect("unexpected write after failure")).unwrap_err();
            assert_eq!(writes.len(), 0);
            assert_eq!(err.raw_os_error(), errno);
            if errno.is_none() {
                assert_eq!(err.kind(), io::ErrorKind::WriteZero);
            }
        }
    }
}
