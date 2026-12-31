use super::*;
use rustix::{
    io::{Errno, FdFlags, fcntl_getfd, fcntl_setfd},
    process::{WaitId, WaitIdOptions, waitid},
};
use std::{
    ffi::CString,
    fs::File,
    os::fd::{AsFd, AsRawFd, OwnedFd},
    process::Command,
};

fn deadline() -> Instant {
    Instant::now() + Duration::from_secs(3)
}

pub fn shell(command: &CStr) -> OwnedFd {
    let (_rx, socket) = Receiver::pair().unwrap();
    spawn::spawn(c"/bin/sh", &[c"-c", command], &socket).unwrap()
}

fn assert_reaped(fd: &OwnedFd) {
    assert_eq!(
        waitid(
            WaitId::PidFd(fd.as_fd()),
            WaitIdOptions::EXITED | WaitIdOptions::NOHANG
        )
        .unwrap_err(),
        Errno::CHILD,
    );
}

#[test]
fn launch_seals_the_environment_and_file_table() {
    let unrelated = rustix::io::fcntl_dupfd_cloexec(File::open("/dev/null").unwrap(), 100).unwrap();
    fcntl_setfd(&unrelated, FdFlags::empty()).unwrap();
    let script = CString::new(format!(
        "test ! -e /proc/self/fd/{} && test -S /proc/self/fd/3 && \
         test /proc/self/fd/0 -ef /dev/null && test /proc/self/fd/1 -ef /dev/null && \
         test /proc/self/fd/2 -ef /dev/null && \
         test -r /proc/self/environ || exit 2; /usr/bin/grep -aq . < /proc/self/environ; test $? -eq 1",
        unrelated.as_raw_fd()
    ))
    .unwrap();
    let pidfd = shell(&script);
    assert!(fcntl_getfd(&pidfd).unwrap().contains(FdFlags::CLOEXEC));
    Child::track(pidfd)
        .unwrap()
        .finish(Some(deadline()))
        .unwrap();
    assert!(fcntl_getfd(unrelated).unwrap().is_empty());
}

#[test]
fn failed_exec_does_not_leak_pidfds() {
    // Isolate the descriptor count from other tests (glibc BZ 31695).
    if std::env::var_os("HOWDY_NEXT_TEST_FD_COUNT").is_none() {
        let status = Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "tests::failed_exec_does_not_leak_pidfds"])
            .env("HOWDY_NEXT_TEST_FD_COUNT", "1")
            .status()
            .unwrap();
        assert!(status.success());
        return;
    }
    let count = || std::fs::read_dir("/proc/thread-self/fd").unwrap().count();
    let initial = count();
    for _ in 0..16 {
        let (_rx, socket) = Receiver::pair().unwrap();
        assert_eq!(
            spawn::spawn(c"/dev/null/no-helper", &[], &socket)
                .unwrap_err()
                .kind(),
            io::ErrorKind::NotADirectory
        );
    }
    assert_eq!(count(), initial);
}

#[test]
#[ignore = "run as root in an isolated installation under a host filter denying ppoll and nanosleep with EPERM"]
fn denied_host_waits_prevent_launch() {
    let result = rustix::thread::nanosleep(&Timespec::default());
    assert!(matches!(
        result,
        rustix::thread::NanosleepRelativeResult::Err(Errno::PERM)
    ));
    // Reaching exec would instead return ENOTDIR.
    let error = open_through_helper(c"/dev/null/no-helper", &[], deadline(), |_| {
        panic!("unexpected child")
    })
    .unwrap_err();
    assert_eq!(error.raw_os_error(), Some(libc::EPERM));
    // The worker is not installed yet, so reaching exec would return ENOENT.
    let session = Session::load(c"root", |_| {})
        .unwrap()
        .with_environment(|_| false, |_| false, |_| {})
        .unwrap();
    let error = compare::Comparison::launch(&session).err().unwrap();
    assert_eq!(error.raw_os_error(), Some(libc::EPERM));
}

#[test]
fn spawn_and_protocol_failures_never_return_a_session() {
    for (path, args, kind) in [
        (
            c"/dev/null/no-helper",
            &[][..],
            io::ErrorKind::NotADirectory,
        ),
        (c"/bin/sh", &[c"-c", c"exit 0"], io::ErrorKind::InvalidData),
        (
            c"/bin/sh",
            &[c"-c", c"printf DM >&3; exec /bin/sleep 30"],
            io::ErrorKind::InvalidData,
        ),
    ] {
        let started = Instant::now();
        assert_eq!(
            open_through_helper(path, args, deadline(), |_| {})
                .unwrap_err()
                .kind(),
            kind
        );
        // A helper that sent a bad message is stopped, not waited for.
        assert!(started.elapsed() < Duration::from_secs(2));
    }
    assert_eq!(
        open_through_helper(
            c"/bin/sleep",
            &[c"30"],
            Instant::now() + Duration::from_millis(25),
            |_| {}
        )
        .unwrap_err()
        .kind(),
        io::ErrorKind::TimedOut
    );
}

#[test]
fn abnormal_exit_and_host_reaping_are_diagnostic_only() {
    let mut unrelated = Command::new("/bin/sh")
        .args(["-c", "exit 21"])
        .spawn()
        .unwrap();
    for command in [c"exit 19", c"kill -KILL $$"] {
        let pidfd = shell(command);
        let observer = pidfd.try_clone().unwrap();
        let error = Child::track(pidfd)
            .unwrap()
            .finish(Some(deadline()))
            .unwrap_err();
        assert!(error.to_string().contains("abnormal exit"));
        assert_reaped(&observer);
    }
    let pidfd = shell(c"exit 0");
    waitid(WaitId::PidFd(pidfd.as_fd()), WaitIdOptions::EXITED)
        .unwrap()
        .unwrap();
    let error = Child::track(pidfd)
        .unwrap()
        .finish(Some(deadline()))
        .unwrap_err();
    assert!(error.to_string().contains("reaped"));
    assert_eq!(unrelated.wait().unwrap().code(), Some(21));
}

#[test]
fn stalled_helper_ignoring_term_is_killed_and_reaped() {
    use std::{io::Read as _, os::unix::net::UnixStream};
    let (mut reader, writer) = UnixStream::pair().unwrap();
    reader
        .set_read_timeout(Some(Duration::from_secs(3)))
        .unwrap();
    let socket = rustix::io::fcntl_dupfd_cloexec(writer, 4).unwrap();
    let pidfd = spawn::spawn(
        c"/bin/sh",
        &[c"-c", c"trap '' TERM; printf R >&3; exec /bin/sleep 30"],
        &socket,
    )
    .unwrap();
    let observer = pidfd.try_clone().unwrap();
    let child = Child::track(pidfd).unwrap();
    drop(socket);
    let mut ready = [0];
    reader.read_exact(&mut ready).unwrap();
    assert_eq!(&ready, b"R");
    child.finish(None).unwrap();
    assert_reaped(&observer);
}

#[test]
fn timeout_cancellation_and_unwind_cleanup_reap_only_the_tracked_child() {
    for action in [Some(Instant::now()), None] {
        let pidfd = shell(c"exec /bin/sleep 30");
        let observer = pidfd.try_clone().unwrap();
        let outcome = Child::track(pidfd).unwrap().finish(action);
        if action.is_some() {
            assert_eq!(outcome.unwrap_err().kind(), io::ErrorKind::TimedOut);
        } else {
            outcome.unwrap();
        }
        assert_reaped(&observer);
    }
    let pidfd = shell(c"exec /bin/sleep 30");
    let observer = pidfd.try_clone().unwrap();
    drop(Child::track(pidfd).unwrap());
    assert_reaped(&observer);
}

#[test]
#[ignore = "isolated installed root fixture with helper, shell and synthetic accounts"]
fn installed_session() {
    let root = rustix::process::geteuid().is_root();
    let name = if root { c"root" } else { c"ready" };
    for _ in 0..2 {
        let mut logs = Vec::new();
        let session = Session::load(name, |line| logs.push(line.to_owned())).unwrap();
        if std::env::var_os("EXPECT_HOST_REAP").is_some() {
            assert!(logs.iter().any(|line| line.contains("reaped")), "{logs:?}");
        } else {
            assert_eq!(logs, Vec::<String>::new());
        }
        assert!(matches!(
            session.into_eligible(|key| key == c"SSH_CONNECTION", |_| panic!("lid diagnostic")),
            Err(Unavailable::Ssh)
        ));
        let eligible = Session::load(name, |_| {})
            .unwrap()
            .with_environment(|_| false, |_| false, |_| panic!("lid diagnostic"))
            .unwrap();
        assert!(!eligible.config.core.abort_if_lid_closed);
        assert_eq!(
            eligible.config_file.read().unwrap(),
            b"core.abort_if_lid_closed = false\n"
        );
        let file = eligible.enrollment;
        assert_eq!(file.read().unwrap(), b"fixture");
        assert!(file.as_fd().as_raw_fd() > 2);
    }
    for _ in 0..2 {
        if root {
            assert!(matches!(
                Session::load(c"../bad", |_| {}).unwrap().files.enrollment,
                howdy_next_runtime::Enrollment::InvalidUser
            ));
        } else {
            assert!(Session::load(c"root", |_| {}).is_err());
        }
    }
    if root {
        for (suffix, expected) in [
            ("exit 7", "abnormal exit"),
            ("exec 3>&-; exec /bin/sleep 30", "timed out"),
        ] {
            let script = CString::new(format!(
                "{} open root || exit 1; {suffix}",
                AUTH_HELPER.to_str().unwrap()
            ))
            .unwrap();
            let mut logs = Vec::new();
            let files = open_through_helper(
                c"/bin/sh",
                &[c"-c", &script],
                Instant::now() + Duration::from_secs(1),
                |s| logs.push(s.to_owned()),
            )
            .unwrap();
            assert!(matches!(
                files.enrollment,
                howdy_next_runtime::Enrollment::Ready(_)
            ));
            assert!(logs.iter().any(|s| s.contains(expected)), "{logs:?}");
        }
    }
}
