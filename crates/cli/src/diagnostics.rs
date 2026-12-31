//! The `test` command: live measurements only, never an identity verdict. It saves an image only for
//! `--snapshot`.

use super::{
    Result, args::TestOptions, committed, config, identity, open_camera, snapshot::Snapshot,
};
use howdy_next_config::{DarkThreshold, DevicePath, MatchThreshold};
use howdy_next_enrollment::{Entry, best_match};
use howdy_next_files::{EnrollmentFile, UserName};
use howdy_next_vision::{Brightness, Embedding, Error as VisionError, Located, Outline, Pipeline};
use image::RgbImage;
use std::{
    io::{self, Write},
    time::{Duration, Instant},
};

const REPORT_INTERVAL: Duration = Duration::from_millis(500);

pub fn run(options: TestOptions, out: impl Write) -> Result<()> {
    let config = config()?;
    let video = config.video;
    let (device, warn_no_device) =
        select_device(options.device, video.device_path, video.warn_no_device)?;
    let shot = options
        .snapshot
        .as_deref()
        .map(Snapshot::prepare)
        .transpose()?;
    #[cfg(feature = "gui")]
    let window = !options.headless && shot.is_none();
    #[cfg(feature = "gui")]
    if window {
        super::preview::prepare()?;
    }
    let pipeline = Pipeline::installed()?;
    let entries = match reference_entries(options.user) {
        Ok(entries) => entries,
        Err(error) => {
            super::diagnostic(
                io::stderr().lock(),
                &io::Error::other(format!("comparison disabled: {error}")),
            )?;
            Vec::new()
        }
    };
    let mut strobe = Strobe::default();
    let thresholds = (video.dark_threshold, config.face.match_threshold);
    let diagnose = |frame| {
        analyze(frame, thresholds, &entries, |image| {
            pipeline.faces(image, video.dark_threshold)
        })
    };
    #[cfg(feature = "gui")]
    if window {
        let preview = super::preview::Preview::open()?;
        let mut out = out;
        writeln!(
            out,
            "Press Q or Esc in the window, or Ctrl+C here, to quit; click to toggle slow mode."
        )?;
        out.flush()?;
        let mut camera = open_camera(&device, video.rotate, warn_no_device)?;
        return preview.run(
            video.timeout,
            |slice| {
                let frame = camera.frame(slice)?;
                // The preview keeps waiting on a plain timeout.
                if strobe.unlit(&frame) {
                    return Err(io::ErrorKind::TimedOut.into());
                }
                Ok(frame)
            },
            diagnose,
        );
    }
    let mut camera = open_camera(&device, video.rotate, warn_no_device)?;
    let next_frame = || {
        loop {
            let frame = camera.frame(video.timeout)?;
            if !strobe.unlit(&frame) {
                return Ok(frame);
            }
        }
    };
    match shot {
        Some(file) => save_one(file, &device, next_frame, diagnose, out),
        None => watch(&device, next_frame, diagnose, out),
    }
}

/// Print live reports until the camera fails or the user interrupts.
fn watch(
    device: &DevicePath,
    mut next_frame: impl FnMut() -> io::Result<RgbImage>,
    diagnose: impl Fn(RgbImage) -> Result<Report>,
    mut out: impl Write,
) -> Result<()> {
    writeln!(out, "{}: press Ctrl+C to quit.", device.as_path().display())?;
    let mut printed: Option<Instant> = None;
    loop {
        // Analyze every frame: pausing would leave stale ones queued.
        let report = diagnose(next_frame()?)?.text;
        if printed.is_none_or(|at| at.elapsed() >= REPORT_INTERVAL) {
            writeln!(out, "{report}")?;
            out.flush()?;
            printed = Some(Instant::now());
        }
    }
}

fn save_one(
    file: Snapshot,
    device: &DevicePath,
    next_frame: impl FnOnce() -> io::Result<RgbImage>,
    diagnose: impl FnOnce(RgbImage) -> Result<Report>,
    mut out: impl Write,
) -> Result<()> {
    let frame = next_frame()?;
    let (width, height) = frame.dimensions();
    // The image matters most when diagnosis fails, so save it first.
    publish(file, &frame, &mut out)?;
    let report = diagnose(frame)?.text;
    writeln!(
        out,
        "{}: {width}x{height}. {report}",
        device.as_path().display()
    )?;
    out.flush()?;
    Ok(())
}

fn publish(file: Snapshot, frame: &RgbImage, out: impl Write) -> Result<()> {
    file.save(frame)?;
    committed(out, io::stderr().lock(), "Snapshot saved.");
    Ok(())
}

/// Skips the unlit frames of IR emitters that flash on every other frame.
#[derive(Default)]
struct Strobe(Option<u64>);

impl Strobe {
    /// Flags the first frame and any less than half as bright as the one before it, so a camera
    /// that really goes dark is reported from its second dark frame.
    fn unlit(&mut self, frame: &RgbImage) -> bool {
        let light = frame.as_raw().iter().map(|&byte| u64::from(byte)).sum();
        self.0
            .replace(light)
            .is_none_or(|previous| light < previous / 2)
    }
}

fn select_device(
    override_device: Option<DevicePath>,
    configured: Option<DevicePath>,
    warn_no_device: bool,
) -> Result<(DevicePath, bool)> {
    let from_config = override_device.is_none();
    let device = override_device
        .or(configured)
        .ok_or("no camera configured; set video.device_path or use --device")?;
    Ok((device, from_config && warn_no_device))
}

fn reference_entries(user: Option<UserName>) -> Result<Vec<Entry>> {
    let (name, _) = identity::target(user)?;
    let file = EnrollmentFile::open(&name)?;
    Ok(howdy_next_enrollment::decode(&file.read()?)?)
}

/// One frame's result. The preview draws everything but the text, which is its title.
#[cfg_attr(
    not(any(feature = "gui", test)),
    expect(dead_code, reason = "only the preview draws the faces")
)]
pub struct Report {
    pub text: String,
    /// Too dark to detect or compare a face.
    pub dark: bool,
    pub faces: Vec<Face>,
}

#[derive(Debug, PartialEq)]
pub struct Face {
    pub outline: Outline,
    /// Whether login would accept it.
    pub matched: bool,
    pub caption: String,
}

impl From<&str> for Report {
    fn from(text: &str) -> Self {
        Self {
            text: text.into(),
            dark: false,
            faces: Vec::new(),
        }
    }
}

fn analyze<F: IntoIterator<Item = Located>>(
    frame: RgbImage,
    (dark_threshold, match_threshold): (DarkThreshold, MatchThreshold),
    entries: &[Entry],
    detect: impl FnOnce(RgbImage) -> std::result::Result<F, VisionError>,
) -> Result<Report> {
    let brightness = Brightness::measure(&frame, dark_threshold);
    if brightness == Brightness::Black {
        return Ok(Report {
            dark: true,
            ..Report::from("Frame is completely black; check the camera or IR emitter.")
        });
    }
    let mut faces = Vec::new();
    let mut best: Option<(f32, String)> = None;
    let mut dark = true;
    for (outline, embedding) in detect(frame)? {
        let judged = judge(embedding, match_threshold, entries)?;
        dark &= judged.dark;
        faces.push(Face {
            outline,
            matched: judged.matched,
            caption: judged.caption,
        });
        // The text describes the face closest to a login.
        if best.as_ref().is_none_or(|(score, _)| judged.score > *score) {
            best = Some((judged.score, judged.text));
        }
    }
    let Some((_, text)) = best else {
        return Ok(if brightness == Brightness::Dark {
            Report {
                dark: true,
                ..Report::from("No face detected; frame is too dark.")
            }
        } else {
            "No face detected.".into()
        });
    };
    let text = match faces.len() {
        1 => format!("One face. {text}"),
        count => format!("{count} faces. {text}"),
    };
    Ok(Report { text, dark, faces })
}

struct Judged {
    /// Negative infinity if the face could not be compared.
    score: f32,
    matched: bool,
    dark: bool,
    text: String,
    caption: String,
}

/// Judge one face as login would.
fn judge(
    embedding: std::result::Result<Embedding, VisionError>,
    threshold: MatchThreshold,
    entries: &[Entry],
) -> Result<Judged> {
    let skipped = |dark, text: String, caption: &str| {
        Ok(Judged {
            score: f32::NEG_INFINITY,
            matched: false,
            dark,
            text,
            caption: caption.into(),
        })
    };
    // Ordinary scene content must not end a live preview; model failures must.
    let embedding = match embedding {
        Ok(embedding) => embedding,
        Err(VisionError::TooDark) => {
            return skipped(true, "It is too dark to compare.".into(), "too dark");
        }
        Err(error @ VisionError::UnusableFace) => {
            return skipped(false, format!("Cannot compare: {error}."), "bad angle");
        }
        Err(error) => return Err(error.into()),
    };
    let Some((score, entry)) = best_match(&embedding, entries) else {
        return skipped(
            false,
            "No reference enrollments to compare.".into(),
            "not enrolled",
        );
    };
    let matched = threshold.accepts(score);
    let (relation, caption) = if matched {
        let label = entry.label();
        ("reaches", format!("{label} ({score:.3} >= {threshold})"))
    } else {
        ("is below", format!("no match ({score:.3} < {threshold})"))
    };
    Ok(Judged {
        score,
        matched,
        dark: false,
        text: format!(
            "Highest cosine similarity: {score:.4}, which {relation} the login threshold of {threshold} (diagnostic only, not authentication)."
        ),
        caption,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Cli;
    use clap::Parser;
    use std::path::PathBuf;

    #[test]
    fn snapshots_require_an_explicit_file_and_overrides_use_config_syntax() {
        let Cli::Test(defaults) = Cli::try_parse_from(["howdy-next", "test"]).unwrap() else {
            panic!()
        };
        assert!(
            defaults.snapshot.is_none() && defaults.device.is_none() && defaults.user.is_none()
        );
        for args in [
            "--device /dev/null",
            "--device /dev/video01",
            "--snapshot",
            "image.jpg",
            "-y",
        ] {
            assert!(
                Cli::try_parse_from(
                    ["howdy-next", "test"]
                        .into_iter()
                        .chain(args.split_ascii_whitespace())
                )
                .is_err()
            );
        }
        let Cli::Test(options) = Cli::try_parse_from([
            "howdy-next",
            "test",
            "--snapshot",
            "/root/image.jpg",
            "--device",
            "/dev/v4l/by-path/cam",
            "-U",
            "alice",
        ])
        .unwrap() else {
            panic!()
        };
        assert_eq!(options.snapshot.unwrap(), PathBuf::from("/root/image.jpg"));
        assert_eq!(options.user.unwrap().as_str(), "alice");
    }

    #[test]
    fn strobe_skips_only_the_unlit_half_of_a_flashing_stream() {
        for (levels, shown) in [
            // Flashing emitter, starting on either phase, with or without ambient light.
            (vec![2, 20, 2, 20, 2, 20], vec![1, 3, 5]),
            (vec![20, 2, 20, 2, 20], vec![2, 4]),
            (vec![30, 80, 30, 80], vec![1, 3]),
            // Steady, covered and permanently black cameras are still reported.
            (vec![90, 88, 91], vec![1, 2]),
            (vec![90, 90, 2, 2, 2], vec![1, 3, 4]),
            (vec![0, 0, 0], vec![1, 2]),
        ] {
            let mut strobe = Strobe::default();
            let seen: Vec<_> = (0..levels.len())
                .filter(|&i| !strobe.unlit(&RgbImage::from_pixel(8, 8, image::Rgb([levels[i]; 3]))))
                .collect();
            assert_eq!(seen, shown, "{levels:?}");
        }
    }

    #[test]
    fn preview_is_the_default_and_feature_gated() {
        let headless = Cli::try_parse_from(["howdy-next", "test", "--headless"]);
        assert_eq!(headless.is_ok(), cfg!(feature = "gui"));
        assert!(
            Cli::try_parse_from([
                "howdy-next",
                "test",
                "--headless",
                "--snapshot",
                "/root/test.jpg"
            ])
            .is_err()
        );
        #[cfg(feature = "gui")]
        for (args, enabled) in [(vec![], false), (vec!["--headless"], true)] {
            let Cli::Test(options) =
                Cli::try_parse_from(["howdy-next", "test"].into_iter().chain(args)).unwrap()
            else {
                panic!()
            };
            assert_eq!(options.headless, enabled);
            assert!(options.snapshot.is_none());
        }
    }

    #[test]
    fn no_face_ambiguity_brightness_and_scores_are_distinct() {
        let threshold = (DarkThreshold::default(), MatchThreshold::default());
        let lit = || RgbImage::from_pixel(8, 8, image::Rgb([128; 3]));
        let black = || RgbImage::from_pixel(8, 8, image::Rgb([0; 3]));
        let mut dark_bg = RgbImage::from_pixel(4, 1, image::Rgb([0; 3]));
        dark_bg.put_pixel(0, 0, image::Rgb([200; 3]));
        let face = || Embedding::normalize([1.; 128]).unwrap();
        let outline = Outline {
            bounds: [0.2, 0.2, 0.8, 0.8],
            landmarks: [(0.5, 0.5); 5],
            confidence: 0.9,
        };
        let found = |embedding| Ok(vec![(outline, embedding)]);
        let entry = Entry::new(
            0,
            "example".into(),
            0,
            vec![face(), Embedding::normalize([-1.; 128]).unwrap()],
        )
        .unwrap();

        // Black frame never calls extract.
        assert!(
            analyze(
                black(),
                threshold,
                &[],
                |_| -> std::result::Result<Vec<_>, _> { panic!("must skip black frame") }
            )
            .unwrap()
            .text
            .contains("completely black")
        );

        // Exact threshold boundary (75% dark) is Lit, while 74.9% threshold treats it as Dark.
        assert_eq!(
            analyze(dark_bg.clone(), threshold, &[], |_| Ok(vec![]))
                .unwrap()
                .text,
            "No face detected."
        );
        let strict = (DarkThreshold::try_from(74.9).unwrap(), threshold.1);
        assert!(
            analyze(dark_bg.clone(), strict, &[], |_| Ok(vec![]))
                .unwrap()
                .text
                .contains("too dark")
        );

        // Lit IR face on a dark background still invokes extract and reports similarity.
        let ir_report = analyze(dark_bg, strict, std::slice::from_ref(&entry), |_| {
            found(Ok(face()))
        })
        .unwrap();
        assert!(ir_report.text.contains("1.0000") && ir_report.text.contains("not authentication"));

        assert_eq!(
            analyze(lit(), threshold, &[], |_| Ok(vec![])).unwrap().text,
            "No face detected."
        );
        let bad = || VisionError::Invalid("bad output");
        let detection: std::result::Result<Vec<_>, _> = Err(bad());
        assert!(analyze(lit(), threshold, &[], |_| detection).is_err());
        assert!(analyze(lit(), threshold, &[], |_| found(Err(bad()))).is_err());
        let dark = analyze(lit(), threshold, std::slice::from_ref(&entry), |_| {
            found(Err(VisionError::TooDark))
        })
        .unwrap();
        assert!(dark.text.contains("too dark"));
        assert!(!dark.text.contains("similarity"));
        assert!(
            analyze(lit(), threshold, &[], |_| found(Ok(face())))
                .unwrap()
                .text
                .contains("No reference")
        );
        let report = analyze(lit(), threshold, &[entry], |_| found(Ok(face()))).unwrap();
        assert!(report.text.contains("1.0000") && report.text.contains("not authentication"));
        assert!(!report.dark && dark.dark);
    }

    #[test]
    fn only_an_accepted_score_is_outlined_as_a_match() {
        let threshold = (DarkThreshold::default(), MatchThreshold::default());
        let lit = || RgbImage::from_pixel(8, 8, image::Rgb([128; 3]));
        let face = || Embedding::normalize([1.; 128]).unwrap();
        let outline = Outline {
            bounds: [0.2, 0.2, 0.8, 0.8],
            landmarks: [(0.5, 0.5); 5],
            confidence: 0.9,
        };
        let entry =
            |label: &str, embedding| Entry::new(0, label.into(), 0, vec![embedding]).unwrap();
        let mut other = [0.; 128];
        other[0] = 1.;
        let stranger = entry("other", Embedding::normalize(other).unwrap());
        // The label is the winning enrollment's, not the first one's.
        let known = [stranger, entry("desk", face())];
        for (entries, embedding, text, matched, caption) in [
            (
                &known[..],
                Ok(face()),
                "reaches",
                true,
                "desk (1.000 >= 0.65)",
            ),
            (
                &known[..1],
                Ok(face()),
                "is below",
                false,
                "no match (0.088 < 0.65)",
            ),
            (&[], Ok(face()), "No reference", false, "not enrolled"),
            (
                &known,
                Err(VisionError::TooDark),
                "too dark",
                false,
                "too dark",
            ),
            (
                &known,
                Err(VisionError::UnusableFace),
                "out of view",
                false,
                "bad angle",
            ),
        ] {
            let report =
                analyze(lit(), threshold, entries, |_| Ok([(outline, embedding)])).unwrap();
            assert!(report.text.starts_with("One face. "), "{}", report.text);
            assert!(report.text.contains(text), "{}", report.text);
            let caption = caption.into();
            assert_eq!(
                report.faces,
                [Face {
                    outline,
                    matched,
                    caption
                }]
            );
        }
        // Each face is judged alone, and the text describes the best one.
        let faces = [
            Err(VisionError::UnusableFace),
            Ok(Embedding::normalize(other).unwrap()),
            Ok(face()),
            Err(VisionError::TooDark),
        ]
        .map(|embedding| (outline, embedding));
        let report = analyze(lit(), threshold, &known[1..], |_| Ok(faces)).unwrap();
        assert!(
            report
                .text
                .starts_with("4 faces. Highest cosine similarity: 1.0000")
        );
        assert!(!report.dark);
        assert_eq!(
            report
                .faces
                .iter()
                .map(|face| face.matched)
                .collect::<Vec<_>>(),
            [false, false, true, false]
        );
    }

    #[test]
    fn device_override_omits_config_advice_on_missing_camera() {
        let override_dev: DevicePath = "/dev/video9".parse().unwrap();
        let configured_dev: DevicePath = "/dev/video2".parse().unwrap();
        for (over, conf, warn_cfg, expect_warn) in [
            (
                Some(override_dev.clone()),
                Some(configured_dev.clone()),
                true,
                false,
            ),
            (Some(override_dev.clone()), None, true, false),
            (
                Some(override_dev),
                Some(configured_dev.clone()),
                false,
                false,
            ),
            (None, Some(configured_dev.clone()), true, true),
            (None, Some(configured_dev), false, false),
        ] {
            let chosen = over.clone().or_else(|| conf.clone());
            let (device, warn) = select_device(over, conf, warn_cfg).unwrap();
            assert_eq!(
                Some(device.as_path()),
                chosen.as_ref().map(DevicePath::as_path)
            );
            assert_eq!(warn, expect_warn);
            for kind in [io::ErrorKind::NotFound, io::ErrorKind::PermissionDenied] {
                let err = crate::camera_error(&device, warn, &io::Error::new(kind, "cause"));
                assert_eq!(
                    err.to_string().contains("video.device_path"),
                    expect_warn && kind == io::ErrorKind::NotFound
                );
            }
        }
        assert!(select_device(None, None, true).is_err());
    }

    #[test]
    fn a_reported_snapshot_exists() {
        let directory = tempfile::tempdir().unwrap();
        let path = directory.path().join("shot.jpg");
        let mut out = Vec::new();
        let file = Snapshot::prepare(&path).unwrap();
        publish(file, &RgbImage::new(4, 3), &mut out).unwrap();
        assert_eq!(out, b"Snapshot saved.\n");
        assert_eq!(image::image_dimensions(path).unwrap(), (4, 3));

        out.clear();
        let taken = directory.path().join("taken.jpg");
        let file = Snapshot::prepare(&taken).unwrap();
        std::fs::write(&taken, b"other").unwrap();
        publish(file, &RgbImage::new(4, 3), &mut out).unwrap_err();
        assert_eq!(out, b"");
    }
}
