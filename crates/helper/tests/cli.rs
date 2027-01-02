use howdy_next_files::UserName;
use howdy_next_runtime::{Enrollment, Receiver};
use nix::{libc, unistd::Uid};
use std::{
    os::{
        fd::{AsFd, AsRawFd, BorrowedFd, FromRawFd, OwnedFd},
        unix::net::UnixStream,
    },
    process::{Child, Command, Stdio},
    time::{Duration, Instant},
};

const HELPER: &str = env!("CARGO_BIN_EXE_howdy-next-auth-helper");

#[test]
fn cli_usage_and_unprivileged_rejection() {
    for flag in ["-h", "--help"] {
        let output = Command::new(HELPER).env_clear().arg(flag).output().unwrap();
        assert!(output.status.success(), "{flag}: {output:?}");
        assert_eq!(
            String::from_utf8_lossy(&output.stdout).trim(),
            "Usage: howdy-next-auth-helper open <user>"
        );
        assert_eq!(output.stderr, [] as [u8; 0]);
    }
    for args in [
        [].as_slice(),
        &["open"],
        &["read", "alice"],
        &["open", "alice", "extra"],
    ] {
        let output = Command::new(HELPER)
            .env_clear()
            .args(args)
            .output()
            .unwrap();
        assert!(!output.status.success(), "{args:?}: {output:?}");
        assert_eq!(output.stdout, [] as [u8; 0]);
        assert!(
            String::from_utf8_lossy(&output.stderr)
                .contains("Usage: howdy-next-auth-helper open <user>")
        );
    }
    if !Uid::effective().is_root() {
        let output = Command::new(HELPER)
            .env_clear()
            .args(["open", "alice"])
            .output()
            .unwrap();
        assert!(!output.status.success(), "{output:?}");
        assert!(
            String::from_utf8_lossy(&output.stderr).contains("must be installed setuid root"),
            "{output:?}"
        );
    }
}

#[expect(
    unsafe_code,
    reason = "installed test verifies CLOEXEC and O_RDONLY flags on received descriptors"
)]
fn check_fd_flags(fd: BorrowedFd<'_>) {
    // SAFETY: querying flags of a live borrowed descriptor.
    let descriptor_flags = unsafe { libc::fcntl(fd.as_raw_fd(), libc::F_GETFD) };
    assert!(descriptor_flags >= 0 && descriptor_flags & libc::FD_CLOEXEC != 0);
    // SAFETY: querying access mode of a live borrowed descriptor.
    let status_flags = unsafe { libc::fcntl(fd.as_raw_fd(), libc::F_GETFL) };
    assert_eq!(status_flags & libc::O_ACCMODE, libc::O_RDONLY);
}

#[expect(
    unsafe_code,
    reason = "installed test compares received descriptor identity against installed files"
)]
fn stat_fd(fd: BorrowedFd<'_>) -> libc::stat {
    let mut st = std::mem::MaybeUninit::<libc::stat>::uninit();
    // SAFETY: live borrowed descriptor and writable stat buffer.
    assert_eq!(unsafe { libc::fstat(fd.as_raw_fd(), st.as_mut_ptr()) }, 0);
    // SAFETY: fstat returned 0.
    unsafe { st.assume_init() }
}

fn spawn_helper(helper_bin: &str, account: &str, fd3: Option<OwnedFd>) -> Child {
    let mut command = Command::new("/bin/sh");
    command.env_clear();
    if let Some(fd) = fd3 {
        command
            .args([
                "-c",
                r#"exec "$0" open "$1" 3<&0 0</dev/null"#,
                helper_bin,
                account,
            ])
            .stdin(Stdio::from(fd));
    } else {
        command.args([
            "-c",
            r#"exec "$0" open "$1" 3<&- 0</dev/null"#,
            helper_bin,
            account,
        ]);
    }
    command
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .unwrap()
}

#[test]
#[ignore = "isolated installed fixture with setuid/root helper, config.toml, and ready/missing/empty/public/foreign accounts"]
#[expect(
    unsafe_code,
    reason = "installed test creates an unconnected seqpacket socket"
)]
fn installed_helper_executable_matrix() {
    use std::os::unix::fs::MetadataExt as _;

    let helper_bin = std::env::var("HOWDY_NEXT_HELPER_BIN")
        .unwrap_or_else(|_| howdy_next_files::AUTH_HELPER.to_str().unwrap().to_owned());
    let deadline = || Instant::now() + Duration::from_secs(3);
    let config_meta = std::fs::metadata(howdy_next_files::ConfigFile::PATH).unwrap();
    let caller = std::env::var("HOWDY_NEXT_HELPER_USER").unwrap_or_else(|_| "root".to_owned());
    if let Ok(expected_state) = std::env::var("HOWDY_NEXT_HELPER_EXPECT") {
        let (rx, tx) = Receiver::pair().unwrap();
        let child = spawn_helper(&helper_bin, &caller, Some(tx));
        let received = rx.receive(deadline()).unwrap();
        let output = child.wait_with_output().unwrap();
        assert!(output.status.success(), "{output:?}");
        assert_eq!(output.stdout, [] as [u8; 0]);
        assert_eq!(output.stderr, [] as [u8; 0], "{output:?}");
        check_fd_flags(received.config.as_fd());
        let cfg_stat = stat_fd(received.config.as_fd());
        assert_eq!(
            (cfg_stat.st_dev, cfg_stat.st_ino),
            (config_meta.dev(), config_meta.ino())
        );
        match (expected_state.as_str(), received.enrollment) {
            ("ready", Enrollment::Ready(file)) => {
                check_fd_flags(file.as_fd());
                let enr_stat = stat_fd(file.as_fd());
                assert_eq!(enr_stat.st_uid, 0);
                assert_eq!(enr_stat.st_mode & 0o7777, 0o600);
                assert_eq!(enr_stat.st_nlink, 1);
                // Only root can traverse 0700 USER_MODELS_DIR directly.
                if Uid::effective().is_root() {
                    let user: UserName = caller.parse().unwrap();
                    let leaf = std::fs::metadata(format!(
                        "{}/{}",
                        howdy_next_files::USER_MODELS_DIR,
                        user.filename()
                    ))
                    .unwrap();
                    assert_eq!((enr_stat.st_dev, enr_stat.st_ino), (leaf.dev(), leaf.ino()));
                }
                assert_ne!(file.read().unwrap(), [] as [u8; 0]);
            }
            ("missing", Enrollment::Missing) => (),
            ("invalid", Enrollment::InvalidStorage(err)) => {
                let user: UserName = caller.parse().unwrap();
                assert!(!err.to_string().contains(&user.filename()));
            }
            (other, actual) => panic!("expected {other}, got {actual:?}"),
        }

        // End-to-end R1 check: closed peer during invalid storage must never leak storage cause to stderr.
        if expected_state == "invalid" {
            let (rx, tx) = Receiver::pair().unwrap();
            drop(rx);
            let output = spawn_helper(&helper_bin, &caller, Some(tx))
                .wait_with_output()
                .unwrap();
            assert!(!output.status.success());
            let stderr = String::from_utf8_lossy(&output.stderr);
            let user: UserName = caller.parse().unwrap();
            assert!(stderr.contains("send runtime descriptors"), "{stderr}");
            assert!(!stderr.contains(&user.filename()), "{stderr}");
            assert!(!stderr.contains("empty enrollment"), "{stderr}");
            assert!(!stderr.contains("must be private"), "{stderr}");
        }
    }

    // Invalid account name and wrong-user mismatch fail closed without publishing. Between two
    // non-root accounts, only the passwd check stands between a caller and another's face data.
    let mismatch = if caller == "root" { "nobody" } else { "root" };
    let neighbor = if caller == "ready" {
        "missing"
    } else {
        "ready"
    };
    for bad_user in ["../bad", mismatch, neighbor] {
        let (rx, tx) = Receiver::pair().unwrap();
        let child = spawn_helper(&helper_bin, bad_user, Some(tx));
        assert!(rx.receive(deadline()).is_err());
        let output = child.wait_with_output().unwrap();
        assert!(!output.status.success(), "{bad_user}: {output:?}");
    }

    // Bad inherited fd 3 (closed, stream socket, unconnected seqpacket) fails closed.
    let (stream, _peer) = UnixStream::pair().unwrap();
    // SAFETY: valid AF_UNIX SOCK_SEQPACKET socket creation.
    let unconnected =
        unsafe { libc::socket(libc::AF_UNIX, libc::SOCK_SEQPACKET | libc::SOCK_CLOEXEC, 0) };
    assert!(unconnected >= 0);
    // SAFETY: fresh descriptor owned solely here.
    let unconnected = unsafe { OwnedFd::from_raw_fd(unconnected) };
    for fd3 in [None, Some(OwnedFd::from(stream)), Some(unconnected)] {
        let output = spawn_helper(&helper_bin, &caller, fd3)
            .wait_with_output()
            .unwrap();
        assert!(!output.status.success(), "{output:?}");
        assert!(
            String::from_utf8_lossy(&output.stderr).contains("descriptor 3"),
            "{output:?}"
        );
    }
}
