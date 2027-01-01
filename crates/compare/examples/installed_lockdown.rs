//! Single-threaded integration check for an isolated installation with pinned assets.
//! The normal Rust test harness itself creates threads before running a test.
#![cfg(not(test))]

#[path = "../src/filter.rs"]
mod filter;
#[path = "../src/privileges.rs"]
mod privileges;
#[path = "../src/startup.rs"]
mod startup;
#[path = "../../vision/src/synthetic.rs"]
mod synthetic;

use howdy_next_runtime::Verdict;
use std::io;

fn main() {
    let result = startup::run(
        || Ok((std::time::Duration::from_secs(4), ())),
        |()| {
            assert!(rustix::thread::no_new_privs().unwrap());
            assert_eq!(
                rustix::process::dumpable_behavior().unwrap(),
                rustix::process::DumpableBehavior::NotDumpable
            );
            Ok(())
        },
        |()| {
            assert!(std::env::var_os("EXPECT_ASSET_FAILURE").is_none());
            if std::env::var_os("EXPECT_CAMERA_FAILURE").is_some() {
                startup::report("camera", &io::Error::other("fixture"));
                return Err(Verdict::InvalidDevice);
            }
            Ok(())
        },
        |()| {
            assert!(std::env::var_os("EXPECT_CAMERA_FAILURE").is_none());
            assert!(!rustix::process::geteuid().is_root());
            assert_eq!(
                std::fs::File::open("/dev/null").unwrap_err().raw_os_error(),
                Some(libc::EACCES)
            );
            Ok(())
        },
        |(), pipeline, _| {
            // Only a detected face reaches the recognizer.
            for (frame, found) in [
                (image::RgbImage::new(640, 360), false),
                (synthetic::face(), true),
            ] {
                let threshold = howdy_next_config::DarkThreshold::default();
                let mut faces = pipeline.faces(frame, threshold).unwrap();
                let embedding = faces.next().map(|(_, embedding)| embedding.unwrap());
                assert_eq!(embedding.is_some(), found);
            }
            // The end report must reach PAM through the filter.
            io::Write::write_all(&mut io::stderr(), b"report").unwrap();
            Verdict::Timeout
        },
    );
    std::process::exit(result as i32);
}
