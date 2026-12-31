//! Caller-thread, echo-off conversations on the verified controlling terminal.

use howdy_next_files::{above_stdio, thread_descriptors};
use pam_sys2::{PAM_CONV_ERR, PAM_MAX_RESP_SIZE, PAM_SYSTEM_ERR};
use rustix::{
    event::{PollFd, PollFlags, Timespec, poll},
    fd::{AsFd, AsRawFd, BorrowedFd, OwnedFd},
    fs::{
        CWD, FileType, FlockOperation, Mode, OFlags, ResolveFlags, flock, fstat, fstatfs, makedev,
        openat, openat2,
    },
    io::{Errno, read, write},
    process::{Pid, PidfdFlags, pidfd_open},
    termios::{
        InputModes, LocalModes, OptionalActions, OutputModes, QueueSelector,
        SpecialCodeIndex as Cc, Termios, tcflush, tcgetattr, tcsetattr,
    },
};
use std::{
    ffi::{CStr, OsStr},
    io,
    marker::PhantomData,
    os::unix::ffi::OsStrExt,
    path::Path,
    sync::atomic::{AtomicBool, Ordering},
};
use zeroize::{Zeroize, Zeroizing};

#[derive(Debug)]
pub struct Terminal {
    fd: OwnedFd,
    sid: Pid,
    lock: Option<OwnedFd>,
    // Only the cancellation flag crosses threads.
    caller: PhantomData<*mut ()>,
}

// Linux can return zero for IDs hidden by a PID namespace.
#[expect(
    unsafe_code,
    reason = "check raw process group IDs before assuming nonzero Pids"
)]
fn foreground(fd: BorrowedFd<'_>) -> bool {
    // SAFETY: neither query takes pointers; fd stays live through the query.
    unsafe {
        let group = libc::getpgrp();
        group > 0 && libc::tcgetpgrp(fd.as_raw_fd()) == group
    }
}

#[expect(
    unsafe_code,
    reason = "validate a possibly namespace-hidden session ID"
)]
fn session(fd: BorrowedFd<'_>) -> Option<Pid> {
    // SAFETY: tcgetsid only queries the borrowed terminal.
    let id = unsafe { libc::tcgetsid(fd.as_raw_fd()) };
    if id > 0 { Pid::from_raw(id) } else { None }
}

// TIOCGDEV reports the underlying device even for /dev/tty, tty0 and console.
#[expect(unsafe_code, reason = "rustix has no TIOCGDEV binding")]
fn device(fd: BorrowedFd<'_>) -> Option<u64> {
    let mut number = 0_u32;
    // SAFETY: Linux TIOCGDEV writes one unsigned int to the live output slot.
    let status = unsafe { libc::ioctl(fd.as_raw_fd(), libc::TIOCGDEV, &raw mut number) };
    (status == 0).then_some(u64::from(number))
}

fn aliases() -> [(&'static [u8], u64); 3] {
    [
        (b"/dev/tty", makedev(5, 0)),
        (b"/dev/tty0", makedev(4, 0)),
        (b"/dev/console", makedev(5, 1)),
    ]
}

fn foreground_stdio() -> Option<u64> {
    [
        io::stdin().as_fd(),
        io::stdout().as_fd(),
        io::stderr().as_fd(),
    ]
    .into_iter()
    .find_map(|fd| {
        let info = fstat(fd).ok()?;
        if FileType::from_raw_mode(info.st_mode) != FileType::CharacterDevice
            || !foreground(fd)
            || tcgetattr(fd).is_err()
        {
            return None;
        }
        let id = device(fd)?;
        // A PTY master can answer TIOCGPGRP for its peer; it is not that terminal.
        (info.st_rdev == id || aliases().iter().any(|&(_, dev)| dev == info.st_rdev)).then_some(id)
    })
}

// A session has one controlling tty. Its leader's pidfs inode
// is shared across tty aliases and procfs mounts. This pidfd is never signalled.
fn lock_session(sid: Pid) -> io::Result<OwnedFd> {
    const PID_FS_MAGIC: libc::c_long = 0x5049_4446;
    let fd = above_stdio(pidfd_open(sid, PidfdFlags::empty())?)?;
    if fstatfs(&fd)?.f_type != PID_FS_MAGIC {
        return Err(Errno::NOTSUP.into());
    }
    flock(&fd, FlockOperation::NonBlockingLockExclusive)?;
    Ok(fd)
}

impl Drop for Terminal {
    fn drop(&mut self) {
        // Also release on unwinding: a fork may have duplicated the open description.
        if let Some(lock) = &self.lock {
            let _ = rustix::io::retry_on_intr(|| flock(lock, FlockOperation::Unlock));
        }
    }
}

impl Terminal {
    /// # Errors
    /// Rejects a `PAM_TTY` that cannot be tied to foreground standard I/O.
    pub fn open(name: &CStr) -> io::Result<Self> {
        let expected = foreground_stdio().ok_or(Errno::NOTTY)?;
        let path = Path::new("/dev")
            .join(OsStr::from_bytes(name.to_bytes()))
            .canonicalize()?;
        if !path.starts_with("/dev") || name.is_empty() {
            return Err(Errno::NOTTY.into());
        }

        // Pin the resolved node without invoking a device driver. Never reopen a mutable path.
        let node = above_stdio(openat2(
            CWD,
            &path,
            OFlags::PATH | OFlags::CLOEXEC,
            Mode::empty(),
            ResolveFlags::NO_SYMLINKS,
        )?)?;
        let target = fstat(&node)?;
        let alias = aliases().contains(&(path.as_os_str().as_bytes(), target.st_rdev));
        if FileType::from_raw_mode(target.st_mode) != FileType::CharacterDevice
            || (target.st_rdev != expected && !alias)
        {
            return Err(Errno::NOTTY.into());
        }
        let fd = above_stdio(openat(
            above_stdio(thread_descriptors()?)?,
            node.as_raw_fd().to_string(),
            OFlags::RDWR | OFlags::NOCTTY | OFlags::NONBLOCK | OFlags::CLOEXEC,
            Mode::empty(),
        )?)?;
        let opened = fstat(&fd)?;
        if FileType::from_raw_mode(opened.st_mode) != FileType::CharacterDevice
            || (opened.st_dev, opened.st_ino, opened.st_rdev)
                != (target.st_dev, target.st_ino, target.st_rdev)
            || !foreground(fd.as_fd())
            || tcgetattr(&fd).is_err()
            || device(fd.as_fd()) != Some(expected)
            || foreground_stdio() != Some(expected)
        {
            return Err(Errno::NOTTY.into());
        }
        let sid = session(fd.as_fd()).ok_or(Errno::NOTTY)?;
        Ok(Self {
            fd,
            sid,
            lock: Some(lock_session(sid)?),
            caller: PhantomData,
        })
    }

    pub fn release(self) -> Result<(), i32> {
        self.release_with(|lock| flock(lock, FlockOperation::Unlock))
    }

    fn release_with(
        mut self,
        mut unlock: impl FnMut(&OwnedFd) -> rustix::io::Result<()>,
    ) -> Result<(), i32> {
        let lock = self.lock.as_ref().ok_or(PAM_SYSTEM_ERR)?;
        rustix::io::retry_on_intr(|| unlock(lock)).map_err(|_| PAM_SYSTEM_ERR)?;
        self.lock.take();
        Ok(())
    }

    /// Read a password without a trailing NUL or line ending.
    ///
    /// # Errors
    /// Returns `PAM_SYSTEM_ERR` if terminal cleanup fails, otherwise `PAM_CONV_ERR` on failure.
    pub fn password(
        self,
        prompt: &CStr,
        cancelled: &AtomicBool,
    ) -> Result<Zeroizing<Vec<u8>>, i32> {
        let answer = self.read(prompt, cancelled);
        self.release()?;
        answer
    }

    fn read(&self, prompt: &CStr, cancelled: &AtomicBool) -> Result<Zeroizing<Vec<u8>>, i32> {
        let fd = self.fd.as_fd();
        if cancelled.load(Ordering::Acquire)
            || !foreground(fd)
            || session(fd) != Some(self.sid)
            || Some(device(fd).ok_or(PAM_CONV_ERR)?) != foreground_stdio()
        {
            return Err(PAM_CONV_ERR);
        }
        let original = tcgetattr(fd).map_err(|_| PAM_CONV_ERR)?;
        let mut hidden = original.clone();
        hidden.input_modes.insert(InputModes::ICRNL);
        hidden
            .input_modes
            .remove(InputModes::INLCR | InputModes::IGNCR);
        hidden
            .output_modes
            .insert(OutputModes::OPOST | OutputModes::ONLCR);
        hidden
            .local_modes
            .insert(LocalModes::ICANON | LocalModes::IEXTEN);
        hidden
            .local_modes
            .remove(LocalModes::ISIG | LocalModes::ECHO | LocalModes::ECHONL | LocalModes::EXTPROC);
        // Keep kernel editing, but deliver interrupt/suspend as line endings instead of signals.
        hidden.special_codes[Cc::VLNEXT] = libc::_POSIX_VDISABLE;
        hidden.special_codes[Cc::VEOL] = original.special_codes[Cc::VINTR];
        hidden.special_codes[Cc::VEOL2] = original.special_codes[Cc::VSUSP];

        // Never spin on SIGTTOU if foreground ownership changed during setup.
        tcsetattr(fd, OptionalActions::Now, &hidden).map_err(|_| PAM_CONV_ERR)?;
        let mut guard = Restore {
            fd,
            original: Some(&original),
            discard: false,
        };
        let answer = guard.prompt(prompt.to_bytes(), &hidden, cancelled);
        guard.restore()?;
        if cancelled.load(Ordering::Acquire) {
            return Err(PAM_CONV_ERR);
        }
        answer
    }
}

// Linux can accept only part of a tcsetattr request. Verify every setting we change.
fn applied(fd: BorrowedFd<'_>, expected: &Termios) -> bool {
    tcgetattr(fd).is_ok_and(|actual| {
        actual.local_modes == expected.local_modes
            && actual.input_modes == expected.input_modes
            && actual.output_modes == expected.output_modes
            && [Cc::VLNEXT, Cc::VEOL, Cc::VEOL2]
                .into_iter()
                .all(|i| actual.special_codes[i] == expected.special_codes[i])
    })
}

struct Restore<'a> {
    fd: BorrowedFd<'a>,
    original: Option<&'a Termios>,
    discard: bool,
}

impl Restore<'_> {
    fn prompt(
        &mut self,
        mut text: &[u8],
        mode: &Termios,
        cancelled: &AtomicBool,
    ) -> Result<Zeroizing<Vec<u8>>, i32> {
        if !applied(self.fd, mode) {
            return Err(PAM_CONV_ERR);
        }
        while !text.is_empty() {
            let n = transfer(self.fd, PollFlags::OUT, cancelled, || write(self.fd, text))?;
            self.discard = true;
            text = &text[n..];
        }
        self.discard = true;
        let answer = read_password(self.fd, mode, cancelled)?;
        self.discard = false;
        answer.ok_or(PAM_CONV_ERR)
    }

    fn restore(&mut self) -> Result<(), i32> {
        self.restore_with_flush(|fd| tcflush(fd, QueueSelector::IFlush))
    }

    fn restore_with_flush(
        &mut self,
        flush: impl FnMut(BorrowedFd<'_>) -> rustix::io::Result<()>,
    ) -> Result<(), i32> {
        self.restore_with(
            flush,
            |fd, original| tcsetattr(fd, OptionalActions::Now, original),
            foreground,
        )
    }

    fn restore_with(
        &mut self,
        mut flush: impl FnMut(BorrowedFd<'_>) -> rustix::io::Result<()>,
        mut set_attr: impl FnMut(BorrowedFd<'_>, &Termios) -> rustix::io::Result<()>,
        mut is_foreground: impl FnMut(BorrowedFd<'_>) -> bool,
    ) -> Result<(), i32> {
        let Some(original) = self.original.take() else {
            return Ok(());
        };
        // Flush both sides of the transition: raw mode would expose a partial secret.
        let flushed_before = !self.discard || flush(self.fd).is_ok();
        // One nonblocking attempt only: Ctrl-S must not delay restoring echo.
        let _ = write(self.fd, b"\n");
        let mut restored = false;
        for _ in 0..3 {
            match set_attr(self.fd, original) {
                Err(Errno::INTR) if is_foreground(self.fd) => (),
                result => {
                    restored = result.is_ok() && applied(self.fd, original);
                    break;
                }
            }
        }
        let flushed_after = !self.discard || flush(self.fd).is_ok();
        (flushed_before && restored && flushed_after)
            .then_some(())
            .ok_or(PAM_SYSTEM_ERR)
    }
}

impl Drop for Restore<'_> {
    fn drop(&mut self) {
        let _ = self.restore();
    }
}

fn transfer(
    fd: BorrowedFd<'_>,
    event: PollFlags,
    cancelled: &AtomicBool,
    mut operation: impl FnMut() -> rustix::io::Result<usize>,
) -> Result<usize, i32> {
    let timeout = Timespec {
        tv_sec: 0,
        tv_nsec: 100_000_000,
    };
    let mut fds = [PollFd::new(&fd, event)];
    while !cancelled.load(Ordering::Acquire) && foreground(fd) {
        match poll(&mut fds, Some(&timeout)) {
            Ok(0) | Err(Errno::INTR) => continue,
            Ok(_) if fds[0].revents() == event => (),
            _ => return Err(PAM_CONV_ERR),
        }
        if cancelled.load(Ordering::Acquire) || !foreground(fd) {
            return Err(PAM_CONV_ERR);
        }
        match operation() {
            Err(Errno::INTR | Errno::AGAIN) => (),
            Ok(0) | Err(_) => return Err(PAM_CONV_ERR),
            Ok(count) => return Ok(count),
        }
    }
    Err(PAM_CONV_ERR)
}

fn read_password(
    fd: BorrowedFd<'_>,
    mode: &Termios,
    cancelled: &AtomicBool,
) -> Result<Option<Zeroizing<Vec<u8>>>, i32> {
    // One Linux N_TTY canonical line per read; never reallocate a secret-bearing buffer.
    const LIMIT: usize = PAM_MAX_RESP_SIZE as usize;
    let mut line = Zeroizing::new(vec![0_u8; 4096]);
    // Leave room for the caller's C terminator even at the PAM limit.
    let mut answer = Zeroizing::new(Vec::with_capacity(LIMIT + 1));
    let mut overflow = false;
    let signals = [Cc::VINTR, Cc::VQUIT, Cc::VSUSP].map(|i| mode.special_codes[i]);
    loop {
        let n = transfer(fd, PollFlags::IN, cancelled, || read(fd, &mut line[..]))?;
        for &byte in &line[..n] {
            match byte {
                // Even an oversized line is complete; do not discard the next line.
                b'\r' | b'\n' => return Ok((!overflow).then_some(answer)),
                0 => return Err(PAM_CONV_ERR),
                _ if signals.contains(&byte) => return Err(PAM_CONV_ERR),
                _ if overflow => (),
                // The kernel handled VERASE. Also accept the other common Backspace byte.
                8 | 127 => {
                    while let Some(last) = answer.last_mut() {
                        let continuation =
                            mode.input_modes.contains(InputModes::IUTF8) && *last & 0xc0 == 0x80;
                        last.zeroize();
                        answer.pop();
                        if !continuation {
                            break;
                        }
                    }
                }
                _ if answer.len() == LIMIT => overflow = true,
                _ => answer.push(byte),
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use rustix::{
        fs::fcntl_getfl,
        io::{FdFlags, fcntl_getfd},
        process::{ioctl_tiocsctty, setsid},
        pty::{OpenptFlags, grantpt, ioctl_tiocgptpeer, openpt, ptsname, unlockpt},
        termios::{Action, tcflow},
    };
    use std::{
        env,
        fs::File,
        io::{Read, Write},
        mem::ManuallyDrop,
        process::Command,
        thread,
    };

    fn pair() -> (File, OwnedFd) {
        let flags = OpenptFlags::RDWR | OpenptFlags::NOCTTY | OpenptFlags::CLOEXEC;
        let master = openpt(flags).unwrap();
        grantpt(&master).unwrap();
        unlockpt(&master).unwrap();
        let slave = ioctl_tiocgptpeer(&master, flags).unwrap();
        (master.into(), slave)
    }

    #[test]
    fn hangup_prevents_restoration() {
        let (master, slave) = pair();
        let original = tcgetattr(&slave).unwrap();
        let mut guard = Restore {
            fd: slave.as_fd(),
            original: Some(&original),
            discard: true,
        };
        drop(master);
        // Concurrent child creation can keep a CLOEXEC master alive until exec.
        let mut fds = [PollFd::new(&slave, PollFlags::empty())];
        let timeout = Timespec {
            tv_sec: 2,
            tv_nsec: 0,
        };
        poll(&mut fds, Some(&timeout)).unwrap();
        assert!(fds[0].revents().contains(PollFlags::HUP));
        assert_eq!(guard.restore(), Err(PAM_SYSTEM_ERR));
    }

    #[test]
    fn either_flush_failure_is_reported_after_both_attempts_and_restoration() {
        let (_master, slave) = pair();
        let original = tcgetattr(&slave).unwrap();
        let mut hidden = original.clone();
        hidden.make_raw();
        for failures in [[true, false], [false, true], [true, true], [false, false]] {
            tcsetattr(&slave, OptionalActions::Now, &hidden).unwrap();
            let mut guard = Restore {
                fd: slave.as_fd(),
                original: Some(&original),
                discard: true,
            };
            let mut attempts = 0;
            let result = guard.restore_with_flush(|fd| {
                assert!(applied(fd, [&hidden, &original][attempts]));
                let failed = failures[attempts];
                attempts += 1;
                if failed {
                    Err(Errno::IO)
                } else {
                    tcflush(fd, QueueSelector::IFlush)
                }
            });
            assert_eq!(attempts, 2);
            assert_eq!(
                result,
                if failures.contains(&true) {
                    Err(PAM_SYSTEM_ERR)
                } else {
                    Ok(())
                }
            );
            assert!(applied(slave.as_fd(), &original));
        }
    }

    #[test]
    fn restore_bounds_eintr_retries_and_stops_when_backgrounded() {
        let (_master, slave) = pair();
        let original = tcgetattr(&slave).unwrap();
        let mut hidden = original.clone();
        hidden.make_raw();

        // Succeeds on the 3rd attempt when foregrounded.
        tcsetattr(&slave, OptionalActions::Now, &hidden).unwrap();
        let mut guard = Restore {
            fd: slave.as_fd(),
            original: Some(&original),
            discard: false,
        };
        let mut calls = 0;
        assert_eq!(
            guard.restore_with(
                |_| Ok(()),
                |fd, term| {
                    calls += 1;
                    if calls < 3 {
                        Err(Errno::INTR)
                    } else {
                        tcsetattr(fd, OptionalActions::Now, term)
                    }
                },
                |_| true,
            ),
            Ok(())
        );
        assert_eq!(calls, 3);

        // Fails closed after 3 EINTRs without spinning.
        tcsetattr(&slave, OptionalActions::Now, &hidden).unwrap();
        let mut guard = Restore {
            fd: slave.as_fd(),
            original: Some(&original),
            discard: false,
        };
        let mut calls = 0;
        assert_eq!(
            guard.restore_with(
                |_| Ok(()),
                |_, _| {
                    calls += 1;
                    Err(Errno::INTR)
                },
                |_| true,
            ),
            Err(PAM_SYSTEM_ERR)
        );
        assert_eq!(calls, 3);

        // Stops immediately after 1 EINTR if foreground ownership was lost.
        tcsetattr(&slave, OptionalActions::Now, &hidden).unwrap();
        let mut guard = Restore {
            fd: slave.as_fd(),
            original: Some(&original),
            discard: false,
        };
        let mut calls = 0;
        assert_eq!(
            guard.restore_with(
                |_| Ok(()),
                |_, _| {
                    calls += 1;
                    Err(Errno::INTR)
                },
                |_| false,
            ),
            Err(PAM_SYSTEM_ERR)
        );
        assert_eq!(calls, 1);
    }

    #[test]
    fn controlling_terminal() {
        const CHILD: &str = "HOWDY_NATIVE_PTY_TEST";
        if env::var_os(CHILD).is_none() {
            let output = Command::new(env::current_exe().unwrap())
                .args([
                    "--exact",
                    "native::tests::controlling_terminal",
                    "--nocapture",
                ])
                .env(CHILD, "1")
                .output()
                .unwrap();
            assert!(output.status.success(), "{output:?}");
            assert_eq!(output.stderr, b"verified\n");
            return;
        }
        setsid().unwrap();
        let (master, slave) = pair();
        // Leave a master reference in the shared table until process exit to avoid SIGHUP.
        let master = ManuallyDrop::new(master);
        #[expect(
            unsafe_code,
            reason = "exercise descriptor reopening with a private task table"
        )]
        // SAFETY: unshare only this task's file table, closing no live descriptor.
        unsafe {
            assert_eq!(
                libc::syscall(
                    libc::SYS_close_range,
                    u32::MAX,
                    u32::MAX,
                    libc::CLOSE_RANGE_UNSHARE
                ),
                0
            );
        }
        ioctl_tiocsctty(&slave).unwrap();
        let name = ptsname(&*master, Vec::new()).unwrap();
        assert!(Terminal::open(&name).is_err());
        check_stdio_eligibility(&master, &slave, &name);
        let (other, _peer) = pair();
        let unrelated = ptsname(other, Vec::new()).unwrap();
        for invalid in [c"", c"null", c"/dev", c"../etc/passwd", &unrelated] {
            assert!(Terminal::open(invalid).is_err(), "{invalid:?}");
        }
        check_other_terminal_stays_closed();
        let alias = Terminal::open(c"tty").unwrap();
        #[expect(
            unsafe_code,
            reason = "test the reverse stdio alias in the private session"
        )]
        // SAFETY: the alias descriptor is live and stdin is unused by the test runner.
        unsafe {
            assert_eq!(libc::dup2(alias.fd.as_raw_fd(), libc::STDIN_FILENO), 0);
        }
        let id = device(alias.fd.as_fd());
        let inherited = alias.lock.as_ref().unwrap().try_clone().unwrap();
        assert_eq!(
            Terminal::open(&name).unwrap_err().kind(),
            io::ErrorKind::WouldBlock
        );
        alias.release().unwrap();
        let tty = Terminal::open(&name).unwrap();
        drop(inherited);
        assert_eq!(id, device(tty.fd.as_fd()));
        assert!(tty.fd.as_raw_fd() > 2);
        assert!(fcntl_getfd(&tty.fd).unwrap().contains(FdFlags::CLOEXEC));
        assert!(fcntl_getfl(&tty.fd).unwrap().contains(OFlags::NONBLOCK));
        let mut raw = tcgetattr(&slave).unwrap();
        raw.make_raw();
        raw.input_modes
            .insert(InputModes::IUTF8 | InputModes::IGNCR);
        raw.output_modes.remove(OutputModes::ONLCR);
        // A normal shell leaves ISIG on: Ctrl-C must abort the prompt, not signal the host.
        raw.local_modes
            .insert(LocalModes::ISIG | LocalModes::ECHO | LocalModes::ECHONL | LocalModes::EXTPROC);
        tcsetattr(&slave, OptionalActions::Now, &raw).unwrap();
        assert_eq!(tty.read(c"?", &AtomicBool::new(true)), Err(PAM_CONV_ERR));

        check_overlap(&tty, &master, &raw);
        check_input(&tty, &master, &raw);
        check_configured_keys(&tty, &master, &raw);
        check_oversized_typeahead(&tty, &master, &raw);
        check_early_enter(&tty, &master, &raw);
        let inherited = tty.lock.as_ref().unwrap().try_clone().unwrap();
        assert_eq!(tty.release_with(|_| Err(Errno::PERM)), Err(PAM_SYSTEM_ERR));
        let alias = Terminal::open(c"tty").unwrap();
        drop(inherited);
        check_cancellation(&alias, &master, &raw);
        check_transfer(&alias);
        check_lost_foreground(&alias, &master, &raw);
        check_background(&alias, &raw);
        alias.release().unwrap();
        eprintln!("verified");
    }

    #[expect(
        unsafe_code,
        reason = "isolated test process verifies stdio eligibility edge cases"
    )]
    fn check_stdio_eligibility(master: &File, slave: &OwnedFd, name: &CStr) {
        // SAFETY: isolated child owns stdio descriptors and watchdog timer.
        unsafe {
            libc::alarm(10);
            // PTY master on stdin is rejected even though TIOCGPGRP answers for its peer.
            assert_eq!(libc::dup2(master.as_raw_fd(), libc::STDIN_FILENO), 0);
            assert!(Terminal::open(name).is_err());
            assert!(Terminal::open(c"ptmx").is_err());

            // Closed stdin stays closed when stdout is the controlling TTY.
            let saved_stdout = libc::fcntl(libc::STDOUT_FILENO, libc::F_DUPFD_CLOEXEC, 3);
            assert!(saved_stdout >= 3);
            assert_eq!(libc::close(libc::STDIN_FILENO), 0);
            assert_eq!(libc::dup2(slave.as_raw_fd(), libc::STDOUT_FILENO), 1);
            let via_stdout = Terminal::open(name).unwrap();
            assert!(via_stdout.fd.as_raw_fd() > 2);
            // Nor may a tracked child or the worker's log take the free slot.
            let (log, _) = crate::compare::diagnostics().unwrap();
            assert!(log.as_raw_fd() > 2);
            let (_receiver, socket) = howdy_next_runtime::Receiver::pair().unwrap();
            let child = crate::spawn::spawn(c"/bin/sh", &[c"-c", c"exit 0"], &socket).unwrap();
            let _child = crate::Child::compare(above_stdio(child).unwrap()).unwrap();
            assert_eq!(libc::fcntl(libc::STDIN_FILENO, libc::F_GETFD), -1);
            via_stdout.release().unwrap();

            // Pipe-redirected stdin with TTY stdout still opens cleanly.
            let (pipe_r, pipe_w) = io::pipe().unwrap();
            assert_eq!(libc::dup2(pipe_r.as_raw_fd(), libc::STDIN_FILENO), 0);
            let via_pipe_stdin = Terminal::open(name).unwrap();
            via_pipe_stdin.release().unwrap();
            drop((pipe_r, pipe_w));

            // So does stderr alone.
            assert_eq!(libc::dup2(saved_stdout, libc::STDOUT_FILENO), 1);
            assert_eq!(libc::close(saved_stdout), 0);
            let saved_stderr = libc::fcntl(libc::STDERR_FILENO, libc::F_DUPFD_CLOEXEC, 3);
            assert_eq!(libc::dup2(slave.as_raw_fd(), libc::STDERR_FILENO), 2);
            let via_stderr = Terminal::open(name);
            assert_eq!(libc::dup2(saved_stderr, libc::STDERR_FILENO), 2);
            assert_eq!(libc::close(saved_stderr), 0);
            via_stderr.unwrap().release().unwrap();

            // Attach slave to stdin for the remaining checks.
            assert_eq!(libc::dup2(slave.as_raw_fd(), libc::STDIN_FILENO), 0);
        }

        // A FIFO under /dev (e.g., /dev/shm) must be rejected via O_PATH without blocking.
        let fifo_rel = format!("shm/howdy-next-fifo-{}", std::process::id());
        let fifo_full = format!("/dev/{fifo_rel}");
        let _ = std::fs::remove_file(&fifo_full);
        if rustix::fs::mkfifoat(CWD, &fifo_full, Mode::RUSR | Mode::WUSR).is_ok() {
            let fifo_cstr = std::ffi::CString::new(fifo_rel).unwrap();
            assert!(Terminal::open(&fifo_cstr).is_err());
            let _ = std::fs::remove_file(&fifo_full);
            // A link to the terminal is as good as its real name.
            std::os::unix::fs::symlink(name.to_str().unwrap(), &fifo_full).unwrap();
            let via_link = Terminal::open(&fifo_cstr);
            let _ = std::fs::remove_file(&fifo_full);
            via_link.unwrap().release().unwrap();
        }
    }

    /// Opening a terminal can change it, so a wrong `PAM_TTY` must be refused before that.
    fn check_other_terminal_stays_closed() {
        let master =
            openpt(OpenptFlags::RDWR | OpenptFlags::NOCTTY | OpenptFlags::CLOEXEC).unwrap();
        grantpt(&master).unwrap();
        unlockpt(&master).unwrap();
        let name = ptsname(&master, Vec::new()).unwrap();
        assert!(Terminal::open(&name).is_err());
        // The master reports a hangup once its terminal was opened and closed again.
        let mut fds = [PollFd::new(&master, PollFlags::empty())];
        poll(&mut fds, Some(&Timespec::default())).unwrap();
        assert!(!fds[0].revents().contains(PollFlags::HUP));
    }

    fn check_overlap(tty: &Terminal, mut master: &File, raw: &Termios) {
        thread::scope(|scope| {
            scope.spawn(|| {
                let mut prompt = [0];
                master.read_exact(&mut prompt).unwrap();
                assert_eq!(&prompt, b"?");
                let hidden = tcgetattr(io::stdin()).unwrap();
                assert!(!hidden.local_modes.contains(LocalModes::ECHO));
                assert_eq!(
                    Terminal::open(c"tty").unwrap_err().kind(),
                    io::ErrorKind::WouldBlock
                );
                assert!(applied(io::stdin().as_fd(), &hidden));
                master.write_all(b"first\n").unwrap();
            });
            assert_eq!(&*tty.read(c"?", &AtomicBool::new(false)).unwrap(), b"first");
        });
        let mut newline = [0; 2];
        master.read_exact(&mut newline).unwrap();
        assert_eq!(&newline, b"\r\n");
        assert!(applied(tty.fd.as_fd(), raw));
    }

    fn check_oversized_typeahead(tty: &Terminal, mut master: &File, raw: &Termios) {
        let cancelled = AtomicBool::new(false);
        thread::scope(|scope| {
            scope.spawn(|| {
                let mut prompt = [0];
                master.read_exact(&mut prompt).unwrap();
                assert_eq!(&prompt, b"?");
                let mut input = vec![b'x'; PAM_MAX_RESP_SIZE as usize + 1];
                input.extend_from_slice(b"\nnext\n");
                master.write_all(&input).unwrap();
            });
            assert_eq!(tty.read(c"?", &cancelled), Err(PAM_CONV_ERR));
        });
        assert!(applied(tty.fd.as_fd(), raw));
        let mut next = [0; 5];
        let fd = tty.fd.as_fd();
        let mut filled = 0;
        while filled < next.len() {
            filled += transfer(fd, PollFlags::IN, &cancelled, || {
                read(fd, &mut next[filled..])
            })
            .unwrap();
        }
        assert_eq!(&next, b"next\n");
        let mut newline = [0; 2];
        master.read_exact(&mut newline).unwrap();
        assert_eq!(&newline, b"\r\n");
    }

    /// A line typed before the prompt still ends in the Enter key's own byte.
    fn check_early_enter(tty: &Terminal, mut master: &File, raw: &Termios) {
        let mut quiet = raw.clone();
        quiet.local_modes.remove(LocalModes::ECHO);
        tcsetattr(&tty.fd, OptionalActions::Now, &quiet).unwrap();
        master.write_all(b"early\r").unwrap();
        poll(&mut [PollFd::new(&tty.fd, PollFlags::IN)], None).unwrap();
        assert_eq!(&*tty.read(c"?", &AtomicBool::new(false)).unwrap(), b"early");
        let mut output = [0; 3];
        master.read_exact(&mut output).unwrap();
        assert_eq!(&output, b"?\r\n");
        tcsetattr(&tty.fd, OptionalActions::Now, raw).unwrap();
    }

    type Case<'a> = (&'a [u8], Result<&'a [u8], i32>);

    /// The terminal can use other editing and signal keys than ours, or no UTF-8.
    fn check_configured_keys(tty: &Terminal, master: &File, raw: &Termios) {
        let mut keys = raw.clone();
        keys.special_codes[Cc::VERASE] = 8;
        keys.special_codes[Cc::VINTR] = 1;
        keys.special_codes[Cc::VQUIT] = 2;
        keys.special_codes[Cc::VSUSP] = 5;
        let mut bytes = keys.clone();
        bytes.input_modes.remove(InputModes::IUTF8);
        bytes.special_codes[Cc::VERASE] = 127;
        for (mode, cases) in [
            (
                &keys,
                &[
                    (b"ab\x7fc\n".as_slice(), Ok(b"ac".as_slice())),
                    (b"\xc3\xa9\x7fc\n", Ok(b"c")),
                    (b"a\x03\x1c\x1ab\n", Ok(b"a\x03\x1c\x1ab")),
                    (b"ab\x01", Err(PAM_CONV_ERR)),
                    (b"ab\x02cd\n", Err(PAM_CONV_ERR)),
                    (b"ab\x05", Err(PAM_CONV_ERR)),
                ][..],
            ),
            (&bytes, &[(b"\xc3\xa9\x08\n", Ok(b"\xc3"))]),
        ] {
            tcsetattr(&tty.fd, OptionalActions::Now, mode).unwrap();
            check_lines(tty, master, mode, cases);
        }
        tcsetattr(&tty.fd, OptionalActions::Now, raw).unwrap();
    }

    fn check_input(tty: &Terminal, master: &File, raw: &Termios) {
        let mut longest = [b'x'; 513];
        longest[512] = b'\n';
        let mut oversized = [b'x'; 514];
        oversized[513] = b'\n';
        let cases: &[Case<'_>] = &[
            (b"\n", Ok(b"")),
            (b"bad\x15a\xc3\xa9\x08b\x7f\xff\r", Ok(b"a\xff")),
            (b"ab\x04c\n", Ok(b"abc")),
            (&longest, Ok(&longest[..512])),
            (&oversized, Err(PAM_CONV_ERR)),
            (b"abc\0d\n", Err(PAM_CONV_ERR)),
            (b"abc\x03", Err(PAM_CONV_ERR)),
            (b"abc\x1a", Err(PAM_CONV_ERR)),
            (b"ab\x1cde\n", Err(PAM_CONV_ERR)),
            (b"\x04", Err(PAM_CONV_ERR)),
            (b"one two\x17six\n", Ok(b"one six")),
            // Literal-next is disabled, so ^U still erases the line.
            (b"a\x16\x15b\n", Ok(b"b")),
        ];
        check_lines(tty, master, raw, cases);
    }

    fn check_lines(tty: &Terminal, mut master: &File, raw: &Termios, cases: &[Case<'_>]) {
        for &(input, expected) in cases {
            let result = thread::scope(|scope| {
                scope.spawn(|| {
                    let mut prompt = [0];
                    master.read_exact(&mut prompt).unwrap();
                    assert_eq!(&prompt, b"?");
                    master.write_all(input).unwrap();
                });
                tty.read(c"?", &AtomicBool::new(false))
            });
            assert_eq!(
                result.as_ref().map(|v| v.as_slice()).map_err(|&e| e),
                expected
            );
            let mut newline = [0; 2];
            master.read_exact(&mut newline).unwrap();
            assert_eq!(&newline, b"\r\n");
            assert!(applied(tty.fd.as_fd(), raw));
        }
    }

    fn check_transfer(tty: &Terminal) {
        let live = AtomicBool::new(false);
        let mut results = [Err(Errno::INTR), Err(Errno::AGAIN), Ok(3)].into_iter();
        let count = transfer(tty.fd.as_fd(), PollFlags::OUT, &live, || {
            results.next().unwrap()
        });
        assert_eq!(count, Ok(3));
        // End of file and hangup are failures, never an empty password.
        for failure in [Ok(0), Err(Errno::IO)] {
            assert_eq!(
                transfer(tty.fd.as_fd(), PollFlags::OUT, &live, || failure),
                Err(PAM_CONV_ERR)
            );
        }
    }

    /// A shell can take the terminal back during the prompt. The settings then stay hidden.
    #[expect(
        unsafe_code,
        reason = "move this private terminal between process groups"
    )]
    fn check_lost_foreground(tty: &Terminal, mut master: &File, raw: &Termios) {
        use std::os::unix::process::CommandExt as _;
        let mut other = Command::new("/bin/sleep")
            .arg("30")
            .process_group(0)
            .spawn()
            .unwrap();
        let fd = tty.fd.as_raw_fd();
        let group = other.id().cast_signed();
        let answer = thread::scope(|scope| {
            scope.spawn(|| {
                let mut prompt = [0];
                master.read_exact(&mut prompt).unwrap();
                // SAFETY: this isolated session leader owns the terminal and both process groups.
                assert_eq!(unsafe { libc::tcsetpgrp(fd, group) }, 0);
            });
            tty.read(c"?", &AtomicBool::new(false))
        });
        // SAFETY: a background process may take its terminal back while it ignores SIGTTOU.
        unsafe {
            let previous = libc::signal(libc::SIGTTOU, libc::SIG_IGN);
            assert_eq!(libc::tcsetpgrp(fd, libc::getpgrp()), 0);
            libc::signal(libc::SIGTTOU, previous);
        }
        other.kill().unwrap();
        other.wait().unwrap();
        assert_eq!(answer, Err(PAM_SYSTEM_ERR));
        tcsetattr(&tty.fd, OptionalActions::Now, raw).unwrap();
    }

    #[expect(
        unsafe_code,
        reason = "move this private terminal between process groups"
    )]
    fn check_background(tty: &Terminal, raw: &Termios) {
        use std::os::unix::process::CommandExt as _;
        let mut other = Command::new("/bin/sleep")
            .arg("30")
            .process_group(0)
            .spawn()
            .unwrap();
        let fd = tty.fd.as_raw_fd();
        // SAFETY: this isolated session leader owns the terminal and both process groups.
        unsafe {
            libc::signal(libc::SIGTTOU, libc::SIG_IGN);
            assert_eq!(libc::tcsetpgrp(fd, other.id().cast_signed()), 0);
        }
        let live = AtomicBool::new(false);
        let answer = tty.read(c"?", &live);
        let moved = transfer(tty.fd.as_fd(), PollFlags::OUT, &live, || {
            panic!("used a background terminal")
        });
        // SAFETY: reclaim the same terminal for this still-live process group.
        unsafe { assert_eq!(libc::tcsetpgrp(fd, libc::getpgrp()), 0) };
        other.kill().unwrap();
        other.wait().unwrap();
        assert_eq!(answer, Err(PAM_CONV_ERR));
        assert_eq!(moved, Err(PAM_CONV_ERR));
        assert!(applied(tty.fd.as_fd(), raw));
    }

    fn check_cancellation(tty: &Terminal, mut master: &File, raw: &Termios) {
        let cancelled = AtomicBool::new(false);
        thread::scope(|scope| {
            scope.spawn(|| {
                let mut prompt = [0];
                master.read_exact(&mut prompt).unwrap();
                assert_eq!(&prompt, b"?");
                master.write_all(b"partial").unwrap();
                cancelled.store(true, Ordering::Release);
            });
            assert_eq!(tty.read(c"?", &cancelled), Err(PAM_CONV_ERR));
        });
        assert!(applied(tty.fd.as_fd(), raw));
        assert_eq!(read(&tty.fd, &mut [0; 16]), Err(Errno::AGAIN));

        tcflow(&tty.fd, Action::OOff).unwrap();
        cancelled.store(false, Ordering::Release);
        let fd = &tty.fd;
        thread::scope(|scope| {
            scope.spawn(|| {
                while !tcgetattr(fd)
                    .unwrap()
                    .local_modes
                    .contains(LocalModes::ICANON)
                {
                    thread::yield_now();
                }
                cancelled.store(true, Ordering::Release);
            });
            assert_eq!(tty.read(c"?", &cancelled), Err(PAM_CONV_ERR));
        });
        assert!(applied(tty.fd.as_fd(), raw));
        tcflow(&tty.fd, Action::OOn).unwrap();
    }
}
