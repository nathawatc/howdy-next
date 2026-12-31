//! The preview window: root reads the camera, and an unprivileged renderer gets only RGB frames and
//! diagnostic text.
//!
//! - The feed goes to the invoking desktop user, never to the account given with `--user`.
//! - Before the camera opens, the renderer runs in a fresh process without inherited privileged
//!   descriptors. It proves that it has no privileges before it contacts the display server.
//! - The camera side drops its privileges permanently once the camera is open.
//! - Both sides disable memory dumps again after each exec or credential change.

use crate::{
    Result,
    diagnostics::Report,
    identity,
    overlay::{self, Stats},
    window,
};
use image::{RgbImage, imageops::FilterType};
use nix::{
    libc,
    unistd::{
        Gid, ResGid, ResUid, Uid, User, getgroups, getresgid, getresuid, setgroups, setresgid,
        setresuid,
    },
};
use rustix::{
    process::{DumpableBehavior, dumpable_behavior, set_dumpable_behavior},
    thread::{CapabilitySets, capabilities, no_new_privs, set_no_new_privs},
};
use std::{
    borrow::Cow,
    env, fs,
    io::{self, Read, Write},
    net::Shutdown,
    os::{
        fd::{AsFd, OwnedFd},
        unix::{fs::FileTypeExt, net::UnixStream, process::CommandExt},
    },
    path::Path,
    process::{Child, Command, ExitStatus, Stdio},
    time::{Duration, Instant},
};

const TIMEOUT: Duration = Duration::from_secs(10);
const CAPTURE_SLICE: Duration = Duration::from_millis(100);
const EXECUTABLE: &str = "/proc/self/exe";

pub fn prepare() -> Result<()> {
    // RTen can start persistent workers during model loading. They must inherit NNP.
    set_no_new_privs(true)?;
    protect_memory()
}

fn protect_memory() -> Result<()> {
    set_dumpable_behavior(DumpableBehavior::NotDumpable)?;
    if dumpable_behavior()? != DumpableBehavior::NotDumpable {
        return Err("cannot protect preview memory".into());
    }
    Ok(())
}

pub struct Preview {
    child: Option<Child>,
    stream: UnixStream,
    uid: Uid,
    gid: Gid,
}

impl Preview {
    pub fn open() -> Result<Self> {
        // The comparison target (--user) never selects the recipient of the feed.
        let (name, expected) = identity::target(None).map_err(
            |_| "preview requires a verified non-root desktop session via sudo, doas or pkexec; use --headless without one",
        )?;
        let account = User::from_name(name.as_str())?
            .filter(|u| {
                Some(u.uid) == expected
                    && u.name == name.as_str()
                    && !u.uid.is_root()
                    && !matches!(u.gid.as_raw(), 0 | u32::MAX)
                    && u.dir.is_absolute()
            })
            .ok_or("invalid preview account")?;
        // A credential change resets dumpability. Do not expose
        // templates to same-UID tracers even during the transition.
        if !matches!(
            fs::read_to_string("/proc/sys/fs/suid_dumpable")?.trim(),
            "0" | "2"
        ) {
            return Err("preview requires restricted setuid core dumps".into());
        }
        let (stream, peer) = UnixStream::pair()?;
        stream.set_read_timeout(Some(TIMEOUT))?;
        let mut command = renderer(EXECUTABLE, &account);
        command.stdin(Stdio::from(OwnedFd::from(peer)));
        let child = spawn(&mut command)?;
        drop(command);
        Self::from_child(child, stream, account.uid, account.gid)
    }

    fn from_child(child: Child, stream: UnixStream, uid: Uid, gid: Gid) -> Result<Self> {
        let mut preview = Self {
            child: Some(child),
            stream,
            uid,
            gid,
        };
        if !request(&mut preview.stream)? {
            return Err("preview closed before capture".into());
        }
        Ok(preview)
    }

    pub fn run(
        self,
        timeout: Duration,
        capture: impl FnMut(Duration) -> io::Result<RgbImage>,
        diagnose: impl Fn(RgbImage) -> Result<Report>,
    ) -> Result<()> {
        let (uid, gid) = (self.uid, self.gid);
        self.run_with(timeout, || drop_privileges(uid, gid), capture, diagnose)
    }

    fn run_with(
        mut self,
        timeout: Duration,
        drop_creds: impl FnOnce() -> Result<()>,
        mut capture: impl FnMut(Duration) -> io::Result<RgbImage>,
        diagnose: impl Fn(RgbImage) -> Result<Report>,
    ) -> Result<()> {
        drop_creds()?;
        let mut stats = Stats::default();
        loop {
            let Some(frame) = self.capture_or_quit(timeout, &mut capture)? else {
                return self.finish_cleanly();
            };
            let started = Instant::now();
            let report = diagnose(frame.clone())?;
            stats.inference = started.elapsed();
            stats.resolution = frame.dimensions();
            stats.count(Instant::now());
            if !self.present(&frame, &report, &stats)? {
                return self.finish_cleanly();
            }
            if !request(&mut self.stream)? {
                return self.finish_cleanly();
            }
        }
    }

    fn finish_cleanly(&mut self) -> Result<()> {
        match self.reap(Duration::from_secs(1))? {
            Some(status) if status.success() => Ok(()),
            Some(_) => Err("preview failed".into()),
            None => Err("preview did not exit".into()),
        }
    }

    fn capture_or_quit(
        &mut self,
        timeout: Duration,
        capture: &mut impl FnMut(Duration) -> io::Result<RgbImage>,
    ) -> Result<Option<RgbImage>> {
        let deadline = Instant::now() + timeout;
        let mut last = io::Error::from(io::ErrorKind::TimedOut);
        loop {
            if poll_quit(&mut self.stream)? {
                return Ok(None);
            }
            let Some(remaining) = deadline
                .checked_duration_since(Instant::now())
                .filter(|duration| !duration.is_zero())
            else {
                return Err(last.into());
            };
            match capture(remaining.min(CAPTURE_SLICE)) {
                Ok(frame) => return Ok(Some(frame)),
                Err(error) if error.kind() == io::ErrorKind::TimedOut => {
                    // Slices are short: keep an undecodable-frame cause over a later plain timeout.
                    if error.get_ref().is_some() {
                        last = error;
                    }
                }
                Err(error) => return Err(error.into()),
            }
        }
    }

    fn reap(&mut self, timeout: Duration) -> io::Result<Option<ExitStatus>> {
        let deadline = Instant::now() + timeout;
        while let Some(child) = &mut self.child {
            match child.try_wait() {
                Ok(None) if Instant::now() < deadline => {
                    std::thread::sleep(Duration::from_millis(10));
                }
                Ok(None) => break,
                result => {
                    // Never signal after a successful reap or loss of wait ownership.
                    self.child = None;
                    return result;
                }
            }
        }
        Ok(None)
    }

    fn present(&mut self, frame: &RgbImage, report: &Report, stats: &Stats) -> Result<bool> {
        let mut frame = preview_frame(frame);
        overlay::draw(frame.to_mut(), report, stats);
        let report = &report.text;
        let deadline = Instant::now() + TIMEOUT;
        let header = [
            u16::try_from(frame.width())?,
            u16::try_from(frame.height())?,
            u16::try_from(report.len())?,
        ]
        .map(u16::to_le_bytes);
        for mut bytes in [
            header.as_flattened(),
            report.as_bytes(),
            frame.as_raw().as_slice(),
        ] {
            while !bytes.is_empty() {
                self.stream.set_write_timeout(Some(
                    deadline
                        .checked_duration_since(Instant::now())
                        .ok_or_else(|| io::Error::from(io::ErrorKind::TimedOut))?,
                ))?;
                match self.stream.write(bytes) {
                    Ok(0) => return Err(io::Error::from(io::ErrorKind::WriteZero).into()),
                    Ok(n) => bytes = &bytes[n..],
                    Err(error)
                        if matches!(
                            error.kind(),
                            io::ErrorKind::BrokenPipe | io::ErrorKind::ConnectionReset
                        ) =>
                    {
                        if poll_quit(&mut self.stream)? {
                            return Ok(false);
                        }
                        return Err(error.into());
                    }
                    Err(error) => return Err(error.into()),
                }
            }
        }
        Ok(true)
    }
}

fn fit_preview(width: u32, height: u32) -> Option<(u32, u32)> {
    if u64::from(width) * u64::from(height) <= 1280 * 736 {
        return None;
    }
    let by_width = (
        1280_u64,
        (u64::from(height) * 1280 / u64::from(width).max(1)).max(1),
    );
    let by_height = (
        (u64::from(width) * 720 / u64::from(height).max(1)).max(1),
        720_u64,
    );
    let (w, h) = if by_width.1 <= 720 {
        by_width
    } else {
        by_height
    };
    Some((
        u32::try_from(w).unwrap_or(1280),
        u32::try_from(h).unwrap_or(720),
    ))
}

fn preview_frame(frame: &RgbImage) -> Cow<'_, RgbImage> {
    match fit_preview(frame.width(), frame.height()) {
        None => Cow::Borrowed(frame),
        Some((width, height)) => Cow::Owned(image::imageops::resize(
            frame,
            width,
            height,
            FilterType::Triangle,
        )),
    }
}

/// Whether a control message other than a frame request quits the preview.
fn quits(message: u8) -> Result<bool> {
    match message {
        b'Q' => Ok(true),
        b'H' => Ok(false), // An obscured Wayland surface may not receive frame callbacks.
        b'C' => Err("unverified preview credentials".into()),
        b'D' => Err("preview display failed; check Wayland or X11 or use --headless".into()),
        _ => Err("invalid preview request".into()),
    }
}

/// Whether the renderer has quit, without blocking while a camera read is stalled.
fn poll_quit(stream: &mut UnixStream) -> Result<bool> {
    stream.set_nonblocking(true)?;
    let outcome = loop {
        let mut byte = [0];
        match stream.read(&mut byte) {
            Ok(0) => break Err("preview exited unexpectedly".into()),
            Ok(_) => match quits(byte[0]) {
                Ok(false) => (),
                result => break result,
            },
            Err(error) if error.kind() == io::ErrorKind::WouldBlock => break Ok(false),
            Err(error) if error.kind() == io::ErrorKind::Interrupted => (),
            Err(error) => break Err(error.into()),
        }
    };
    let _ = stream.set_nonblocking(false);
    outcome
}

impl Drop for Preview {
    fn drop(&mut self) {
        let _ = self.stream.shutdown(Shutdown::Both);
        if matches!(self.reap(Duration::from_millis(100)), Ok(None))
            && let Some(child) = &mut self.child
        {
            if let Err(error) = child.kill() {
                let _ = writeln!(io::stderr(), "cannot stop preview: {error}");
            }
            if !matches!(self.reap(Duration::from_secs(1)), Ok(Some(_))) {
                let _ = writeln!(io::stderr(), "cannot confirm preview termination");
            }
        }
    }
}

fn request(input: &mut impl Read) -> Result<bool> {
    loop {
        let mut message = [0];
        input
            .read_exact(&mut message)
            .map_err(|err| match err.kind() {
                io::ErrorKind::TimedOut | io::ErrorKind::WouldBlock => {
                    io::Error::other("preview timed out")
                }
                io::ErrorKind::UnexpectedEof => io::Error::other("preview exited unexpectedly"),
                _ => err,
            })?;
        if message[0] == b'N' {
            return Ok(true);
        }
        if quits(message[0])? {
            return Ok(false);
        }
    }
}

fn renderer(program: &str, user: &User) -> Command {
    let uid = user.uid.as_raw();
    let gid = user.gid.as_raw();
    let mut command = Command::new(program);
    command
        .arg("renderer")
        .arg(uid.to_string())
        .arg(gid.to_string())
        .uid(uid)
        .gid(gid)
        .current_dir("/")
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .env_clear()
        .env("HOME", &user.dir)
        .env("USER", &user.name)
        .env("XDG_RUNTIME_DIR", format!("/run/user/{uid}"));
    for key in ["DISPLAY", "XAUTHORITY", "WAYLAND_DISPLAY"] {
        if let Some(value) = env::var_os(key).filter(|v| !v.is_empty()) {
            command.env(key, value);
        }
    }
    command
}

#[expect(
    unsafe_code,
    reason = "seal inherited descriptors in the child before exec"
)]
fn spawn(command: &mut Command) -> io::Result<Child> {
    // SAFETY: this standalone CLI is the sole reaper. Reset inherited SIG_IGN
    // before spawning; use only async-signal-safe syscalls after fork. CLOEXEC keeps Rust's
    // exec-error pipe usable until exec and never invalidates owned descriptors.
    unsafe {
        if libc::signal(libc::SIGCHLD, libc::SIG_DFL) == libc::SIG_ERR {
            return Err(io::Error::last_os_error());
        }
        command.pre_exec(|| {
            if libc::close_range(3, u32::MAX, libc::CLOSE_RANGE_CLOEXEC.cast_signed()) != 0 {
                return Err(io::Error::last_os_error());
            }
            Ok(())
        });
    }
    command.spawn()
}

fn drop_privileges(uid: Uid, gid: Gid) -> Result<()> {
    setgroups(&[])?;
    setresgid(gid, gid, gid)?;
    setresuid(uid, uid, uid)?;
    verify_credentials(uid.as_raw(), gid.as_raw())
}

fn verify_credentials(uid: u32, gid: u32) -> Result<()> {
    // Both setresuid and exec (including Wayland discovery) reset dumpability.
    protect_memory()?;
    if !check_credentials(
        uid,
        gid,
        getresuid()?,
        getresgid()?,
        &getgroups()?,
        no_new_privs()?,
        capabilities(None)?,
        dumpable_behavior()?,
    ) {
        return Err("unverified preview credentials".into());
    }
    Ok(())
}

#[expect(
    clippy::too_many_arguments,
    reason = "pure credential predicate keeps all privilege checks unit-testable"
)]
fn check_credentials(
    uid: u32,
    gid: u32,
    u: ResUid,
    g: ResGid,
    groups: &[Gid],
    nnp: bool,
    caps: CapabilitySets,
    dumpable: DumpableBehavior,
) -> bool {
    valid_ids(uid, [u.real, u.effective, u.saved].map(Uid::as_raw))
        && valid_ids(gid, [g.real, g.effective, g.saved].map(Gid::as_raw))
        && groups.is_empty()
        && nnp
        && caps.permitted.is_empty()
        && caps.effective.is_empty()
        && dumpable == DumpableBehavior::NotDumpable
}

pub fn render(uid: u32, gid: u32) -> Result<()> {
    let stream = UnixStream::from(io::stdin().as_fd().try_clone_to_owned()?);
    if let Err(error) = verify_credentials(uid, gid) {
        let _ = (&stream).write_all(b"C");
        return Err(error);
    }
    if env::var_os("WAYLAND_DISPLAY").is_none()
        && let Some(dir) = env::var_os("XDG_RUNTIME_DIR")
        && let Some(display) = wayland_display(Path::new(&dir))
    {
        // Re-exec unprivileged rather than mutating process-global environment in Rust.
        return Err(Command::new(EXECUTABLE)
            .args(env::args_os().skip(1))
            .env("WAYLAND_DISPLAY", display)
            .exec()
            .into());
    }
    let reader = stream.try_clone()?;
    let stop_stream = stream.try_clone()?;
    window::run(
        || (&stream).write_all(b"N"),
        || (&stream).write_all(b"H"),
        move |clean| finish_stream(&stop_stream, clean),
        move || receive(&mut &reader).map_err(|err| io::Error::other(err.to_string())),
    )
    .inspect_err(|_| {
        // Covers EventLoop::build() failure before window::run invokes finish_stream.
        let _ = (&stream).write_all(b"D");
    })?;
    Ok(())
}

fn finish_stream(stream: &UnixStream, clean: bool) {
    let _ = (&*stream).write_all(if clean { b"Q" } else { b"D" });
    let _ = stream.shutdown(Shutdown::Both);
}

fn wayland_display(dir: &Path) -> Option<String> {
    let mut display = None;
    for entry in fs::read_dir(dir).ok()? {
        let entry = entry.ok()?;
        let Ok(name) = entry.file_name().into_string() else {
            continue;
        };
        if name
            .strip_prefix("wayland-")
            .is_some_and(|suffix| !suffix.is_empty() && suffix.bytes().all(|b| b.is_ascii_digit()))
            && entry.file_type().ok()?.is_socket()
            && display.replace(name).is_some()
        {
            return None;
        }
    }
    display
}

fn receive(input: &mut impl Read) -> Result<(RgbImage, String)> {
    let mut header = [[0; 2]; 3];
    input.read_exact(header.as_flattened_mut())?;
    let [width, height, length] = header.map(u16::from_le_bytes);
    let (width, height) = (u32::from(width), u32::from(height));
    if !(1..=1280 * 736).contains(&(width * height)) || length > 1024 {
        return Err("invalid preview frame".into());
    }
    let mut text = vec![0; usize::from(length)];
    input.read_exact(&mut text)?;
    let mut frame = RgbImage::new(width, height);
    input.read_exact(frame.as_mut())?;
    Ok((frame, String::from_utf8(text)?))
}

fn valid_ids(expected: u32, ids: [u32; 3]) -> bool {
    !matches!(expected, 0 | u32::MAX) && ids == [expected; 3]
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::{fs::symlink, net::UnixListener};
    use tempfile::tempdir;

    #[test]
    fn loss_of_wait_ownership_disarms_cleanup() {
        use rustix::process::{Pid, WaitOptions, waitpid};
        let (stream, _peer) = UnixStream::pair().unwrap();
        let child = Command::new(EXECUTABLE)
            .arg("--list")
            .stdout(Stdio::null())
            .spawn()
            .unwrap();
        let pid = Pid::from_child(&child);
        let mut preview = Preview {
            child: Some(child),
            stream,
            uid: Uid::from_raw(1000),
            gid: Gid::from_raw(1000),
        };
        waitpid(Some(pid), WaitOptions::empty()).unwrap();
        assert_eq!(
            preview.reap(Duration::ZERO).unwrap_err().raw_os_error(),
            Some(libc::ECHILD)
        );
        assert!(preview.child.is_none());
    }

    #[test]
    #[ignore = "run alone in a mapped user namespace with pinned models at the install path"]
    fn isolated_preview_capture_drops_privileges() {
        // This test permanently changes the entire test process's credentials.
        let map = fs::read_to_string("/proc/self/uid_map").unwrap();
        let root = map.split_whitespace().take(3).collect::<Vec<_>>();
        assert!(matches!(root.as_slice(), ["0", outer, "1"] if *outer != "0"));
        // libtest runs the case on its own thread. The waiting harness leader is
        // not an inference worker and predates this thread's per-task NNP setting.
        let harness = std::process::id().to_string();
        assert_eq!(fs::read_dir("/proc/self/task").unwrap().count(), 2);
        prepare().unwrap();
        let pipeline = howdy_next_vision::Pipeline::installed().unwrap();
        let (stream, peer) = UnixStream::pair().unwrap();
        let mut command = Command::new("/usr/bin/cat");
        command
            .stdin(Stdio::from(OwnedFd::from(peer)))
            .stdout(Stdio::null());
        let child = spawn(&mut command).unwrap();
        drop(command);
        let preview = Preview {
            child: Some(child),
            stream,
            uid: Uid::from_raw(1000),
            gid: Gid::from_raw(1000),
        };
        let err = preview
            .run(
                Duration::from_secs(4),
                |_| {
                    assert_eq!(dumpable_behavior().unwrap(), DumpableBehavior::NotDumpable);
                    assert!(
                        pipeline
                            .extract(
                                RgbImage::new(640, 360),
                                howdy_next_config::DarkThreshold::default()
                            )
                            .unwrap()
                            .is_none()
                    );
                    let mut protected = 0;
                    for task in fs::read_dir("/proc/self/task").unwrap() {
                        let task = task.unwrap();
                        let status = fs::read_to_string(task.path().join("status")).unwrap();
                        if task.file_name() != harness.as_str() {
                            assert!(
                                status.lines().any(|line| line == "NoNewPrivs:\t1"),
                                "{status}"
                            );
                            protected += 1;
                        }
                        for field in [
                            "Uid:\t1000\t1000\t1000\t1000",
                            "Gid:\t1000\t1000\t1000\t1000",
                            "CapPrm:\t0000000000000000",
                            "CapEff:\t0000000000000000",
                        ] {
                            assert!(
                                status.lines().any(|line| line == field),
                                "missing {field} in {status}"
                            );
                        }
                    }
                    assert!(protected > 1, "did not exercise RTen workers");
                    set_dumpable_behavior(DumpableBehavior::Dumpable).unwrap();
                    verify_credentials(1000, 1000).unwrap();
                    assert_eq!(dumpable_behavior().unwrap(), DumpableBehavior::NotDumpable);
                    Err(io::Error::other("capture stopped"))
                },
                |_| panic!("diagnosed a failed capture"),
            )
            .unwrap_err();
        assert_eq!(err.to_string(), "capture stopped");
    }

    #[test]
    fn require_exact_non_root_real_effective_and_saved_ids() {
        assert!(valid_ids(1000, [1000; 3]));
        for bad in [0, u32::MAX, 1001] {
            for i in 0..3 {
                let mut ids = [1000; 3];
                ids[i] = bad;
                assert!(!valid_ids(1000, ids));
            }
        }
        for bad in [0, u32::MAX] {
            assert!(!valid_ids(bad, [bad; 3]));
        }
    }

    #[test]
    fn only_frame_demand_starts_capture() {
        assert!(request(&mut &b"HHHHHHN"[..]).unwrap());
        assert!(!request(&mut &b"HQ"[..]).unwrap());
        for (byte, reason) in [
            (b'C', "credentials"),
            (b'D', "display"),
            (0, "invalid"),
            (b'H', "exited unexpectedly"),
        ] {
            assert!(
                request(&mut &[byte][..])
                    .unwrap_err()
                    .to_string()
                    .contains(reason)
            );
        }
    }

    #[test]
    fn automatic_wayland_selection_requires_one_numbered_socket() {
        let temp = tempdir().unwrap();
        let dir = temp.path();
        fs::write(dir.join("wayland-3"), []).unwrap();
        let _other = ["wayland-x", "wayland-"].map(|n| UnixListener::bind(dir.join(n)).unwrap());
        symlink("wayland-x", dir.join("wayland-1")).unwrap();
        assert_eq!(wayland_display(dir), None);
        let _one = UnixListener::bind(dir.join("wayland-10")).unwrap();
        assert_eq!(wayland_display(dir).as_deref(), Some("wayland-10"));
        let _two = UnixListener::bind(dir.join("wayland-0")).unwrap();
        assert_eq!(wayland_display(dir), None);
    }

    #[test]
    fn frame_stream_rejects_truncation_and_bad_lengths_before_allocation() {
        let frame = [1, 0, 1, 0, 1, 0, b'A', 12, 34, 56];
        for end in 0..frame.len() {
            assert!(receive(&mut &frame[..end]).is_err());
        }
        let (image, text) = receive(&mut frame.as_slice()).unwrap();
        assert_eq!(image.as_raw(), &[12, 34, 56]);
        assert_eq!(text, "A");
        for dims in [
            [0_u16, 1, 1],
            [1, 0, 1],
            [u16::MAX, u16::MAX, 1],
            [1, 1, 1025],
        ] {
            let header = dims.map(u16::to_le_bytes);
            assert_eq!(
                receive(&mut header.as_flattened()).unwrap_err().to_string(),
                "invalid preview frame"
            );
        }
    }

    #[test]
    fn high_res_frames_downscale_to_preview_ipc_budget() {
        for (width, height, expected) in [
            (1280, 720, (1280, 720)),
            (1920, 1080, (1280, 720)),
            (3840, 2160, (1280, 720)),
            (1080, 1920, (405, 720)),
        ] {
            let frame = RgbImage::from_pixel(width, height, image::Rgb([10, 20, 30]));
            let (stream, mut peer) = UnixStream::pair().unwrap();
            let child = Command::new("/bin/true").spawn().unwrap();
            let mut preview = Preview {
                child: Some(child),
                stream,
                uid: Uid::from_raw(1000),
                gid: Gid::from_raw(1000),
            };
            let handle = std::thread::spawn(move || receive(&mut peer).unwrap());
            assert!(
                preview
                    .present(&frame, &"ok".into(), &Stats::default())
                    .unwrap()
            );
            let (received, text) = handle.join().unwrap();
            assert_eq!(received.dimensions(), expected);
            assert_eq!(text, "ok");
        }
    }

    #[test]
    fn credential_predicate_checks_all_privilege_slots() {
        use rustix::thread::CapabilitySet;
        let uid = Uid::from_raw(1000);
        let gid = Gid::from_raw(1000);
        let ok_u = ResUid {
            real: uid,
            effective: uid,
            saved: uid,
        };
        let ok_g = ResGid {
            real: gid,
            effective: gid,
            saved: gid,
        };
        let empty = CapabilitySets {
            effective: CapabilitySet::empty(),
            permitted: CapabilitySet::empty(),
            inheritable: CapabilitySet::empty(),
        };
        assert!(check_credentials(
            1000,
            1000,
            ok_u,
            ok_g,
            &[],
            true,
            empty,
            DumpableBehavior::NotDumpable
        ));
        // Supplementary groups, missing NNP, effective/permitted caps, dumpable, UID/GID mismatch.
        assert!(!check_credentials(
            1000,
            1000,
            ok_u,
            ok_g,
            &[gid],
            true,
            empty,
            DumpableBehavior::NotDumpable
        ));
        assert!(!check_credentials(
            1000,
            1000,
            ok_u,
            ok_g,
            &[],
            false,
            empty,
            DumpableBehavior::NotDumpable
        ));
        assert!(!check_credentials(
            1000,
            1000,
            ok_u,
            ok_g,
            &[],
            true,
            CapabilitySets {
                effective: CapabilitySet::WAKE_ALARM,
                ..empty
            },
            DumpableBehavior::NotDumpable
        ));
        assert!(!check_credentials(
            1000,
            1000,
            ok_u,
            ok_g,
            &[],
            true,
            CapabilitySets {
                permitted: CapabilitySet::WAKE_ALARM,
                ..empty
            },
            DumpableBehavior::NotDumpable
        ));
        assert!(!check_credentials(
            1000,
            1000,
            ok_u,
            ok_g,
            &[],
            true,
            empty,
            DumpableBehavior::Dumpable
        ));
        assert!(!check_credentials(
            1001,
            1000,
            ok_u,
            ok_g,
            &[],
            true,
            empty,
            DumpableBehavior::NotDumpable
        ));
    }

    #[test]
    fn spawn_seals_non_cloexec_descriptors_above_stdio() {
        use rustix::io::{FdFlags, fcntl_setfd};
        use std::os::fd::AsRawFd;

        let (reader, _writer) = io::pipe().unwrap();
        // Deliberately clear CLOEXEC on a sentinel fd >= 3 to prove pre_exec close_range seals it.
        fcntl_setfd(&reader, FdFlags::empty()).unwrap();
        let sentinel = reader.as_raw_fd();
        assert!(sentinel >= 3);
        let mut cmd = Command::new("/bin/sh");
        cmd.args(["-c", &format!("test ! -e /proc/self/fd/{sentinel}")]);
        let mut child = spawn(&mut cmd).unwrap();
        assert!(child.wait().unwrap().success());
    }

    #[test]
    fn renderer_never_inherits_the_root_environment() {
        const CHILD: &str = "HOWDY_NEXT_TEST_RENDERER_ENV";
        const LEAKS: [&str; 4] = [
            "XDG_CONFIG_HOME",
            "DBUS_SESSION_BUS_ADDRESS",
            "WAYLAND_SOCKET",
            "LD_LIBRARY_PATH",
        ];
        if env::var_os(CHILD).is_none() {
            let status = Command::new(env::current_exe().unwrap())
                .args([
                    "--exact",
                    "preview::tests::renderer_never_inherits_the_root_environment",
                ])
                .envs(LEAKS.map(|key| (key, "/root/leak")))
                .envs([(CHILD, "1"), ("HOME", "/root"), ("DISPLAY", ":7")])
                .env("WAYLAND_DISPLAY", "")
                .env_remove("XAUTHORITY")
                .status()
                .unwrap();
            assert!(status.success());
            return;
        }
        let mut user = User::from_uid(Uid::current()).unwrap().unwrap();
        user.gid = Gid::current();
        user.dir = "/home/fixture".into();
        user.name = "fixture".into();
        // `yes` ignores the renderer arguments and lives until its environment has been read.
        let mut child = renderer("/usr/bin/yes", &user)
            .stdout(Stdio::piped())
            .spawn()
            .unwrap();
        // Spawn can return before the kernel publishes the new environment; output cannot.
        let started = child.stdout.as_mut().unwrap().read_exact(&mut [0]);
        let environment = fs::read(format!("/proc/{}/environ", child.id()));
        child.kill().unwrap();
        child.wait().unwrap();
        started.unwrap();
        let environment = String::from_utf8(environment.unwrap()).unwrap();
        let mut actual: Vec<_> = environment.split_terminator('\0').collect();
        actual.sort_unstable();
        let runtime = format!("XDG_RUNTIME_DIR=/run/user/{}", user.uid);
        assert_eq!(
            actual,
            ["DISPLAY=:7", "HOME=/home/fixture", "USER=fixture", &runtime]
        );
    }

    #[test]
    fn preview_handshake_stalled_quit_drop_failure_and_bad_exit() {
        // 1. Early Q/C/D/EOF prevents camera open; H heartbeats keep camera unopened until N.
        for early in [b"Q".as_slice(), b"C", b"D", b""] {
            let (stream, mut peer) = UnixStream::pair().unwrap();
            let child = Command::new("/bin/true").spawn().unwrap();
            peer.write_all(early).unwrap();
            drop(peer);
            assert!(
                Preview::from_child(child, stream, Uid::from_raw(1000), Gid::from_raw(1000))
                    .is_err()
            );
        }

        // 2. Heartbeats keep open waiting without starting capture until N arrives.
        let (stream, mut peer) = UnixStream::pair().unwrap();
        let child = Command::new("/bin/true").spawn().unwrap();
        peer.write_all(b"HHN").unwrap();
        let preview =
            Preview::from_child(child, stream, Uid::from_raw(1000), Gid::from_raw(1000)).unwrap();

        // 3. Privilege drop failure prevents capture().
        let err = preview
            .run_with(
                Duration::from_secs(1),
                || Err("drop failed".into()),
                |_| panic!("capture must not run after privilege drop failure"),
                |_| unreachable!(),
            )
            .unwrap_err();
        assert_eq!(err.to_string(), "drop failed");

        // 4. A deadline reports why no frame was usable, even if the last slice was empty.
        let (stream, mut peer) = UnixStream::pair().unwrap();
        let child = Command::new("/bin/true").spawn().unwrap();
        peer.write_all(b"N").unwrap();
        let mut slices = 0;
        let error = Preview::from_child(child, stream, Uid::from_raw(1000), Gid::from_raw(1000))
            .unwrap()
            .run_with(
                Duration::from_millis(30),
                || Ok(()),
                |_| {
                    std::thread::sleep(Duration::from_millis(5));
                    slices += 1;
                    Err(if slices == 1 {
                        io::Error::new(io::ErrorKind::TimedOut, "undecodable")
                    } else {
                        io::ErrorKind::TimedOut.into()
                    })
                },
                |_| panic!("no frame captured"),
            )
            .unwrap_err();
        assert_eq!(error.to_string(), "undecodable");

        // 5. Stalled camera cancels promptly when renderer sends Q, and bad exit fails command.
        for (exit_cmd, expect_ok) in [("/bin/true", true), ("/bin/false", false)] {
            let (stream, mut peer) = UnixStream::pair().unwrap();
            let child = Command::new(exit_cmd).spawn().unwrap();
            peer.write_all(b"N").unwrap();
            let preview =
                Preview::from_child(child, stream, Uid::from_raw(1000), Gid::from_raw(1000))
                    .unwrap();
            let sender = std::thread::spawn(move || {
                std::thread::sleep(Duration::from_millis(60));
                peer.write_all(b"Q").unwrap();
            });
            let started = Instant::now();
            let result = preview.run_with(
                Duration::from_secs(10),
                || Ok(()),
                |slice| {
                    std::thread::sleep(slice.min(Duration::from_millis(20)));
                    Err(io::Error::from(io::ErrorKind::TimedOut))
                },
                |_| panic!("no frame captured"),
            );
            sender.join().unwrap();
            assert!(
                started.elapsed() < Duration::from_secs(2),
                "stalled camera did not cancel on Q"
            );
            assert_eq!(result.is_ok(), expect_ok);
        }
    }

    #[test]
    fn finish_stream_and_present_control_distinguish_quit_and_display_failure() {
        // finish_stream sends Q on clean exit and D on failure, unblocking stalled receive().
        for (clean, expected) in [(true, b'Q'), (false, b'D')] {
            let (mut parent, renderer) = UnixStream::pair().unwrap();
            let reader_stream = renderer.try_clone().unwrap();
            let reader = std::thread::spawn(move || receive(&mut &reader_stream).is_err());
            let started = Instant::now();
            finish_stream(&renderer, clean);
            assert!(reader.join().unwrap());
            assert!(started.elapsed() < Duration::from_secs(1));
            let mut byte = [0];
            parent.read_exact(&mut byte).unwrap();
            assert_eq!(byte[0], expected);
        }

        // present() on BrokenPipe distinguishes clean Q from display failure D.
        let big = RgbImage::from_pixel(1280, 720, image::Rgb([1, 2, 3]));
        for (control, expect_display_err) in [(b'Q', false), (b'D', true)] {
            let (stream, mut peer) = UnixStream::pair().unwrap();
            let child = Command::new("/bin/true").spawn().unwrap();
            let mut preview = Preview {
                child: Some(child),
                stream,
                uid: Uid::from_raw(1000),
                gid: Gid::from_raw(1000),
            };
            peer.write_all(&[control]).unwrap();
            drop(peer);
            let result = preview.present(&big, &"ok".into(), &Stats::default());
            if expect_display_err {
                assert!(result.unwrap_err().to_string().contains("display failed"));
            } else {
                assert!(!result.unwrap());
            }
        }
    }
}
