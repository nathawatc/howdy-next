use howdy_next_runtime::{Receiver, Verdict};
use std::{
    process::{Command, Stdio},
    time::{Duration, Instant},
};

#[test]
#[ignore = "run as root in an isolated installation with /lockdown and the pinned assets"]
fn installed_startup_failures_prevent_inference() {
    use std::{
        io::Write as _,
        os::{
            fd::OwnedFd,
            unix::{net::UnixDatagram, process::CommandExt},
        },
    };
    for (uid, gid, expected) in [
        (0, 0, Verdict::Timeout),
        (1000, 1000, Verdict::Timeout),
        (1000, 0, Verdict::Abort),
    ] {
        let result = Command::new("/lockdown")
            .uid(uid)
            .gid(gid)
            .output()
            .unwrap();
        assert_eq!(result.status.code(), Some(expected as i32), "{result:?}");
        assert_eq!(result.stderr == b"report", expected == Verdict::Timeout);
    }

    let (rx, tx) = UnixDatagram::pair().unwrap();
    rx.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
    let result = Command::new("/bin/sh")
        .args(["-c", "ulimit -n 15 && exec /lockdown"])
        .stderr(Stdio::from(OwnedFd::from(tx)))
        .status()
        .unwrap();
    assert_eq!(result.code(), Some(Verdict::Abort as i32));
    let mut message = [0; 256];
    let n = rx.recv(&mut message).unwrap();
    assert!(message[..n].starts_with(b"howdy-next-compare: limits:"));
    expect_diagnostic(
        "EXPECT_CAMERA_FAILURE",
        Verdict::InvalidDevice,
        "howdy-next-compare: camera: fixture",
    );

    let (reader, mut writer) = std::io::pipe().unwrap();
    rustix::io::ioctl_fionbio(&writer, true).unwrap();

    while writer.write_all(&[0; 4096]).is_ok() {}
    while writer.write_all(&[0]).is_ok() {}
    rustix::io::ioctl_fionbio(&writer, false).unwrap();
    let result = Command::new("/bin/sh")
        .args(["-c", "ulimit -n 15 && exec /lockdown"])
        .stderr(writer)
        .status()
        .unwrap();
    drop(reader);
    assert_eq!(result.code(), Some(Verdict::Abort as i32));
}

#[test]
#[ignore = "isolated installation with /lockdown and missing assets"]
fn missing_assets_prevent_camera_preparation() {
    expect_diagnostic(
        "EXPECT_ASSET_FAILURE",
        Verdict::Abort,
        "howdy-next-compare: assets:",
    );
}

#[test]
#[ignore = "run as root in an isolated installation with /t/howdy-next-compare and the pinned assets"]
fn installed_worker_reports_a_missing_camera() {
    use howdy_next_enrollment::{Entry, encode};
    use std::{fs, os::unix::fs::PermissionsExt as _};
    let face = howdy_next_vision::Embedding::normalize([1.; 128]).unwrap();
    let entry = Entry::new(0, "face".into(), 0, vec![face]).unwrap();
    for (path, bytes) in [
        ("/t/disabled.toml", b"core.disabled = true\n".to_vec()),
        (
            "/t/camera.toml",
            b"video.device_path = \"/dev/video9\"\n".to_vec(),
        ),
        ("/t/face.bin", encode(&[entry]).unwrap()),
    ] {
        fs::write(path, bytes).unwrap();
        fs::set_permissions(path, fs::Permissions::from_mode(0o600)).unwrap();
    }
    for (args, config, expected) in [
        (&["--compare"][..], "camera", Verdict::InvalidDevice),
        // Only the exact arguments from PAM start a scan.
        (&[], "camera", Verdict::Abort),
        (&["--compare", "x"], "camera", Verdict::Abort),
        (&["--compare"], "disabled", Verdict::Abort),
    ] {
        let (receiver, socket) = Receiver::pair().unwrap();
        let output = Command::new("/bin/sh")
            .env_clear()
            .args([
                "-c",
                &format!(r#"exec "$0" "$@" 3<&0 0</dev/null 4</t/{config}.toml 5</t/face.bin"#),
                "/t/howdy-next-compare",
            ])
            .args(args)
            .stdin(Stdio::from(socket))
            .output()
            .unwrap();
        let verdict = receiver.verdict(Instant::now() + Duration::from_secs(3), None);
        assert_eq!(verdict.unwrap(), expected, "{output:?}");
    }
    // Without a verdict socket the worker must stop before it opens the camera.
    let output = Command::new("/bin/sh")
        .env_clear()
        .args([
            "-c",
            r#"exec "$0" --compare 3</dev/null 4</t/camera.toml 5</t/face.bin"#,
            "/t/howdy-next-compare",
        ])
        .output()
        .unwrap();
    assert_eq!(
        output.status.code(),
        Some(Verdict::Abort as i32),
        "{output:?}"
    );
}

fn expect_diagnostic(fixture: &str, verdict: Verdict, prefix: &str) {
    use std::os::{fd::OwnedFd, unix::net::UnixDatagram};
    let (rx, tx) = UnixDatagram::pair().unwrap();
    rx.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
    let result = Command::new("/lockdown")
        .env(fixture, "1")
        .stderr(Stdio::from(OwnedFd::from(tx)))
        .status()
        .unwrap();
    assert_eq!(result.code(), Some(verdict as i32));
    let mut message = [0; 256];
    let n = rx.recv(&mut message).unwrap();
    assert!(message[..n].starts_with(prefix.as_bytes()));
}

#[test]
fn help_and_partial_handoffs_cannot_report_success() {
    for (args, slots) in [
        (&[][..], "4<&- 5<&-"),
        (&["--help"], "4</etc/passwd 5</etc/passwd"),
        (&["--compare", "--help"], "4</etc/passwd 5</etc/passwd"),
        (&["--compare"], "4<&- 5<&-"),
        (&["--compare"], "4</etc/passwd 5<&-"),
        (&["--compare"], "4<&- 5</etc/passwd"),
        (&["--compare"], "4</etc/passwd 5</etc/passwd"),
    ] {
        let (rx, socket) = Receiver::pair().unwrap();
        let mut child = Command::new("/bin/sh")
            .env_clear()
            .args([
                "-c",
                &format!(r#"exec "$0" "$@" 3<&0 0</dev/null {slots}"#),
                env!("CARGO_BIN_EXE_howdy-next-compare"),
            ])
            .args(args)
            .stdin(Stdio::from(socket))
            .spawn()
            .unwrap();
        let result = rx.verdict(Instant::now() + Duration::from_secs(3), None);
        assert_eq!(child.wait().unwrap().code(), Some(Verdict::Abort as i32));
        assert_eq!(result.unwrap(), Verdict::Abort);
    }
}

#[test]
fn decoy_fd3_and_closed_verdict_peer_fail_closed_without_writing_or_sigpipe() {
    use rustix::fs::{MemfdFlags, memfd_create};
    use std::{
        fs::File,
        io::Read as _,
        os::unix::{net::UnixStream, process::ExitStatusExt as _},
    };

    // Anonymous regular file at fd 3 receives zero bytes and exits Abort.
    let observer = File::from(memfd_create(c"decoy", MemfdFlags::CLOEXEC).unwrap());
    let writer = observer.try_clone().unwrap();
    let status = Command::new("/bin/sh")
        .env_clear()
        .args([
            "-c",
            r#"exec "$0" --compare 3<&0 0</dev/null 4<&- 5<&-"#,
            env!("CARGO_BIN_EXE_howdy-next-compare"),
        ])
        .stdin(Stdio::from(writer))
        .status()
        .unwrap();
    assert_eq!(status.code(), Some(Verdict::Abort as i32));
    assert_eq!(observer.metadata().unwrap().len(), 0);

    // SOCK_STREAM socket at fd 3 receives zero bytes and exits Abort.
    let (mut observer, decoy) = UnixStream::pair().unwrap();
    let status = Command::new("/bin/sh")
        .env_clear()
        .args([
            "-c",
            r#"exec "$0" --compare 3<&0 0</dev/null 4<&- 5<&-"#,
            env!("CARGO_BIN_EXE_howdy-next-compare"),
        ])
        .stdin(Stdio::from(std::os::fd::OwnedFd::from(decoy)))
        .status()
        .unwrap();
    assert_eq!(status.code(), Some(Verdict::Abort as i32));
    let mut buf = Vec::new();
    observer.read_to_end(&mut buf).unwrap();
    assert_eq!(buf, [] as [u8; 0]);

    // Closed verdict peer exits cleanly with Abort code rather than dying from SIGPIPE.
    let (rx, socket) = Receiver::pair().unwrap();
    drop(rx);
    let status = Command::new("/bin/sh")
        .env_clear()
        .args([
            "-c",
            r#"exec "$0" --compare 3<&0 0</dev/null 4<&- 5<&-"#,
            env!("CARGO_BIN_EXE_howdy-next-compare"),
        ])
        .stdin(Stdio::from(socket))
        .status()
        .unwrap();
    assert_eq!(status.signal(), None);
    assert_eq!(status.code(), Some(Verdict::Abort as i32));
}
