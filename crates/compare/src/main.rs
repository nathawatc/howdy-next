//! Private worker that PAM starts with a verdict socket, the config and the enrollment.
mod filter;
mod privileges;
mod scan;
mod startup;

use howdy_next_camera::PreparedCamera;
use howdy_next_config::{Config, DarkThreshold, MatchThreshold};
use howdy_next_enrollment::{self as enrollment, Entry};
use howdy_next_files::{ConfigFile, EnrollmentFile};
use howdy_next_runtime::{
    COMPARE_ARGUMENT, CONFIG_FD, ENROLLMENT_FD, SOCKET_FD, Verdict, VerdictSocket,
};

use std::{
    ffi::OsStr,
    io,
    os::{
        fd::{FromRawFd, OwnedFd},
        unix::ffi::OsStrExt,
    },
};

#[expect(
    unsafe_code,
    reason = "claim the three fixed slots exactly once at exec"
)]
fn inherited() -> [io::Result<OwnedFd>; 3] {
    [SOCKET_FD, CONFIG_FD, ENROLLMENT_FD].map(|fd| {
        // SAFETY: single-threaded entry before unrelated opens. F_SETFD checks that
        // the inherited slot is open; no allocation can fill a missing slot here.
        if unsafe { libc::fcntl(fd, libc::F_SETFD, libc::FD_CLOEXEC) } < 0 {
            return Err(io::Error::last_os_error());
        }
        // SAFETY: successful exec transferred this distinct open descriptor to us.
        Ok(unsafe { OwnedFd::from_raw_fd(fd) })
    })
}

fn entries(bytes: &[u8]) -> Result<Vec<Entry>, Verdict> {
    match enrollment::decode(bytes) {
        Ok(entries) if entries.is_empty() => Err(Verdict::NoModel),
        Ok(entries) => Ok(entries),
        Err(enrollment::Error::Incompatible) => Err(Verdict::NoModel),
        Err(_) => Err(Verdict::InvalidStorage),
    }
}

/// The settings of the scan: both thresholds, and whether to report a match.
const fn settings(config: &Config) -> ((DarkThreshold, MatchThreshold), bool) {
    (
        (config.video.dark_threshold, config.face.match_threshold),
        config.debug.end_report,
    )
}

#[expect(
    unsafe_code,
    reason = "exit without running process cleanup after publishing the verdict"
)]
fn main() {
    let [socket, config, enrollment] = inherited();
    let socket = socket.and_then(VerdictSocket::adopt);
    let result = startup::run(
        || {
            let (Ok(config), Ok(enrollment)) = (config, enrollment) else {
                return Err(Verdict::Abort);
            };
            let argument = OsStr::from_bytes(COMPARE_ARGUMENT.to_bytes());
            if socket.is_err() || !std::env::args_os().skip(1).eq([argument]) {
                return Err(Verdict::Abort);
            }
            let config = ConfigFile::adopt(config).map_err(|_| Verdict::Abort)?;
            let bytes = config.read().map_err(|_| Verdict::Abort)?;
            let config = Config::parse(&bytes).map_err(|_| Verdict::Abort)?;
            if config.core.disabled {
                return Err(Verdict::Abort);
            }
            let settings = settings(&config);
            Ok((config.video.timeout, (config.video, settings, enrollment)))
        },
        |(video, settings, enrollment)| {
            let enrollment =
                EnrollmentFile::adopt(enrollment).map_err(|_| Verdict::InvalidStorage)?;
            let entries = entries(&enrollment.read().map_err(|_| Verdict::InvalidStorage)?)?;
            Ok((video, settings, entries))
        },
        |(video, settings, entries)| {
            let device = video.device_path.ok_or(Verdict::InvalidDevice)?;
            let camera = PreparedCamera::open(&device).map_err(|error| {
                startup::report("camera", &error);
                Verdict::InvalidDevice
            })?;
            Ok(((camera, video.rotate), entries, settings))
        },
        |((camera, rotate), entries, settings)| {
            let camera = camera.start(rotate).map_err(|error| {
                startup::report_filtered(&format!("howdy-next-compare: camera: {error}"));
                Verdict::InvalidDevice
            })?;
            Ok((camera, entries, settings))
        },
        |(mut camera, entries, (thresholds, end_report)), pipeline, timeout| {
            scan::scan(
                &mut camera,
                &pipeline,
                &entries,
                timeout,
                thresholds,
                end_report,
            )
        },
    );
    if let Ok(socket) = socket {
        socket.publish(result);
    }
    // SAFETY: _exit does not access Rust data or run atexit handlers.
    unsafe { libc::_exit(result as i32) }
}

#[test]
fn absent_incompatible_and_damaged_enrollment_are_not_interchangeable() {
    let mut empty = enrollment::encode(&[]).unwrap();
    assert_eq!(entries(&empty).unwrap_err(), Verdict::NoModel);
    empty[0] += 1;
    assert_eq!(entries(&empty).unwrap_err(), Verdict::NoModel);
    for damaged in [b"".as_slice(), &[1, 3, 2]] {
        assert_eq!(entries(damaged).unwrap_err(), Verdict::InvalidStorage);
    }
}

#[test]
fn the_scan_uses_the_configured_settings() {
    let toml =
        b"video.dark_threshold = 12.5\nface.match_threshold = 0.83\ndebug.end_report = true\n";
    assert_eq!(
        format!("{:?}", settings(&Config::parse(toml).unwrap())),
        "((DarkThreshold(12.5), MatchThreshold(0.83)), true)"
    );
}
