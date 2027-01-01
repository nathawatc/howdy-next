use howdy_next_enrollment::{MAX_LABEL_BYTES, validate_label};
use howdy_next_files::UserName;
use howdy_next_storage::Store;
use howdy_next_vision::{Brightness, Embedding, Error as VisionError, Located, Pipeline};
use nix::unistd::Uid;
use std::{
    io::{self, BufRead, Write},
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

use super::Result;

/// Enrollment ends when this many samples agree, or fails at the limit.
const SAMPLES: usize = 5;
/// Consecutive frames are nearly identical, so agreement between them would prove nothing.
const SAMPLE_INTERVAL: Duration = Duration::from_millis(200);
const LIMIT: Duration = Duration::from_secs(30);
const HINT_INTERVAL: Duration = Duration::from_secs(1);
/// Lowest cosine similarity between two samples of a steady face. Stricter than a login.
const AGREEMENT: f32 = 0.8;
/// Part of the frame height. A smaller face has too few pixels for a good template.
const MIN_FACE_HEIGHT: f32 = 0.2;

/// What kept a frame from finishing the enrollment, from the least progress to the most.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
enum Obstacle {
    BlackFrame,
    DarkFrame,
    NoFace,
    SeveralFaces,
    SmallFace,
    DarkFace,
    UnusableFace,
    /// A good sample, but not yet enough of them that agree.
    Unsteady,
}

impl Obstacle {
    const fn advice(self) -> &'static str {
        match self {
            Self::BlackFrame => "camera image is black; check the camera or IR emitter",
            Self::DarkFrame => "camera image is too dark; add light",
            Self::NoFace => "no face detected; look into the camera",
            Self::SeveralFaces => "more than one face detected; only one person may be in view",
            Self::SmallFace => "face is too small; move closer",
            Self::DarkFace => "face is too dark; add light",
            Self::UnusableFace => "face is partly out of view or turned too far",
            Self::Unsteady => "hold still and keep looking into the camera",
        }
    }
}

pub fn enroll(
    store: &Store,
    user: &UserName,
    expected_uid: Option<Uid>,
    label: Option<String>,
    yes: bool,
) -> Result<u32> {
    enroll_with(
        label,
        yes,
        |uid| Ok(super::identity::enrollment_uid(user, uid)?),
        expected_uid,
        || {
            let video = super::config()?.video;
            let device = video
                .device_path
                .ok_or("no camera configured; set video.device_path")?;
            // Decode existing data before prompting; append checks it again under lock.
            if let Some(snapshot) = store.inspect(user)? {
                snapshot.entries()?;
            }
            Ok((
                device,
                video.rotate,
                video.dark_threshold,
                Pipeline::installed()?,
            ))
        },
        || prompt_label(io::stdin().lock(), io::stderr().lock()),
        |(device, rotate, dark_threshold, pipeline)| {
            {
                let mut err = io::stderr().lock();
                writeln!(
                    err,
                    "An IR camera is harder to fool than an RGB one, but neither proves liveness. Keep password fallback available."
                )?;
                writeln!(
                    err,
                    "Enrolling {:?}. Only the person being enrolled should look into the camera.",
                    user.as_str()
                )?;
                err.flush()?;
            }
            let mut camera = super::open_camera(&device, rotate, true)?;
            let start = Instant::now();
            capture(
                || start.elapsed(),
                |remaining| Ok(camera.frame(remaining)?),
                |frame| {
                    let brightness = Brightness::measure(&frame, dark_threshold);
                    examine(&brightness, || pipeline.faces(frame, dark_threshold))
                },
                |obstacle| {
                    let _ = writeln!(io::stderr(), "{}.", obstacle.advice());
                },
            )
        },
        |label, embedding, recheck| {
            let unix_seconds = SystemTime::now().duration_since(UNIX_EPOCH)?.as_secs();
            Ok(store.append(user, label, unix_seconds, vec![embedding], recheck)?)
        },
    )
}

#[expect(
    clippy::too_many_arguments,
    reason = "private orchestration seam exercises enrollment account rechecks without hardware"
)]
fn enroll_with<P>(
    supplied: Option<String>,
    yes: bool,
    mut check_uid: impl FnMut(Option<Uid>) -> Result<Uid>,
    expected_uid: Option<Uid>,
    preflight: impl FnOnce() -> Result<P>,
    prompt: impl FnOnce() -> Result<Option<String>>,
    acquire: impl FnOnce(P) -> Result<Embedding>,
    append: impl FnOnce(
        Option<String>,
        Embedding,
        Box<dyn FnOnce() -> io::Result<()> + '_>,
    ) -> Result<u32>,
) -> Result<u32> {
    let uid = check_uid(expected_uid)?;
    let (ready, label) = prepare(supplied, yes, preflight, prompt)?;
    check_uid(Some(uid))?;
    let embedding = acquire(ready)?;
    append(
        label,
        embedding,
        Box::new(move || {
            check_uid(Some(uid))
                .map(drop)
                .map_err(|err| io::Error::new(io::ErrorKind::PermissionDenied, err.to_string()))
        }),
    )
}

fn prepare<P>(
    supplied: Option<String>,
    yes: bool,
    preflight: impl FnOnce() -> Result<P>,
    prompt: impl FnOnce() -> Result<Option<String>>,
) -> Result<(P, Option<String>)> {
    if let Some(label) = &supplied {
        validate_label(label)?;
    }
    let ready = preflight()?;
    let label = if supplied.is_none() && !yes {
        prompt()?
    } else {
        supplied
    };
    Ok((ready, label))
}

fn prompt_label(input: impl BufRead, mut output: impl Write) -> Result<Option<String>> {
    write!(output, "Enter an enrollment label [automatic]: ")?;
    output.flush()?;
    let mut bytes = Vec::new();
    let count = input
        .take(MAX_LABEL_BYTES as u64 + 1)
        .read_until(b'\n', &mut bytes)?;
    if bytes.last() != Some(&b'\n') {
        return Err(if count > MAX_LABEL_BYTES {
            format!("enrollment label exceeds {MAX_LABEL_BYTES} bytes")
        } else {
            "end of input before label confirmation; no enrollment captured".to_owned()
        }
        .into());
    }
    bytes.pop();
    if bytes.is_empty() {
        return Ok(None);
    }
    let label = String::from_utf8(bytes)?;
    validate_label(&label)?;
    Ok(Some(label))
}

/// The template of the only face in a frame, if it is good enough to enroll.
fn examine<F: ExactSizeIterator<Item = Located>>(
    brightness: &Brightness,
    detect: impl FnOnce() -> std::result::Result<F, VisionError>,
) -> std::result::Result<std::result::Result<Embedding, Obstacle>, VisionError> {
    if *brightness == Brightness::Black {
        return Ok(Err(Obstacle::BlackFrame));
    }
    let mut faces = detect()?;
    if faces.len() > 1 {
        return Ok(Err(Obstacle::SeveralFaces));
    }
    let Some((outline, embedding)) = faces.next() else {
        return Ok(Err(if *brightness == Brightness::Dark {
            Obstacle::DarkFrame
        } else {
            Obstacle::NoFace
        }));
    };
    let [_, top, _, bottom] = outline.bounds;
    if bottom - top < MIN_FACE_HEIGHT {
        return Ok(Err(Obstacle::SmallFace));
    }
    match embedding {
        Ok(embedding) => Ok(Ok(embedding)),
        Err(VisionError::TooDark) => Ok(Err(Obstacle::DarkFace)),
        Err(VisionError::UnusableFace) => Ok(Err(Obstacle::UnusableFace)),
        Err(error) => Err(error),
    }
}

/// Collect samples until enough of them agree, and return the most typical one.
fn capture<F>(
    mut elapsed: impl FnMut() -> Duration,
    mut read_frame: impl FnMut(Duration) -> Result<F>,
    mut examine: impl FnMut(
        F,
    ) -> std::result::Result<
        std::result::Result<Embedding, Obstacle>,
        VisionError,
    >,
    mut hint: impl FnMut(Obstacle),
) -> Result<Embedding> {
    // Every sample here agrees with every other one.
    let mut samples: Vec<Embedding> = Vec::new();
    let mut next_sample = Duration::ZERO;
    let mut next_hint = HINT_INTERVAL;
    // The best frame since the last hint counts: IR emitters leave every other frame dark.
    let (mut current, mut shown) = (None, None);
    loop {
        let now = elapsed();
        if now >= next_hint {
            if let Some(obstacle) = current.take() {
                if shown != Some(obstacle) {
                    hint(obstacle);
                }
                shown = Some(obstacle);
            }
            next_hint = now + HINT_INTERVAL;
        }
        let remaining = LIMIT.saturating_sub(now);
        if remaining.is_zero() {
            break;
        }
        let frame = match read_frame(remaining) {
            Ok(frame) => frame,
            // A cause on the first read means every frame was undecodable; report it.
            Err(error)
                if error.downcast_ref::<io::Error>().is_some_and(|e| {
                    e.kind() == io::ErrorKind::TimedOut
                        && (current.or(shown).is_some() || e.get_ref().is_none())
                }) =>
            {
                break;
            }
            Err(error) => return Err(error),
        };
        // Keep reading between samples, or the next one would be an old frame from the queue.
        if elapsed() < next_sample {
            continue;
        }
        let obstacle = match examine(frame)? {
            Ok(sample) => {
                samples.retain(|kept| kept.cosine(&sample) >= AGREEMENT);
                samples.push(sample);
                if samples.len() == SAMPLES {
                    return Ok(most_typical(samples));
                }
                next_sample = elapsed() + SAMPLE_INTERVAL;
                Obstacle::Unsteady
            }
            Err(obstacle) => obstacle,
        };
        current = current.max(Some(obstacle));
    }
    let cause = current
        .or(shown)
        .map_or("the camera sent no frame", Obstacle::advice);
    Err(format!(
        "no enrollment captured in {} seconds: {cause}",
        LIMIT.as_secs()
    )
    .into())
}

/// The sample closest to all others.
fn most_typical(mut samples: Vec<Embedding>) -> Embedding {
    let closeness = |sample: &Embedding| samples.iter().map(|other| sample.cosine(other)).sum();
    let scores: Vec<f32> = samples.iter().map(closeness).collect();
    let best = (0..scores.len())
        .max_by(|&a, &b| scores[a].total_cmp(&scores[b]))
        .expect("at least one sample");
    samples.swap_remove(best)
}

#[cfg(test)]
mod tests {
    use super::*;
    use howdy_next_vision::Outline;
    use std::{cell::Cell, io::Cursor};

    #[test]
    fn interactive_labels_require_a_complete_bounded_line() {
        for (input, expected) in [
            ("\nunused", None),
            ("front door\n", Some("front door")),
            ("éééééééééééé\n", Some("éééééééééééé")),
        ] {
            let mut output = Vec::new();
            let ((), label) = prepare(
                None,
                false,
                || Ok(()),
                || prompt_label(input.as_bytes(), &mut output),
            )
            .unwrap();
            assert_eq!(label.as_deref(), expected);
            assert!(output.ends_with(b"[automatic]: "));
        }
        for input in [
            b"".as_slice(),
            b"unterminated",
            b" \n",
            b"a/b\n",
            b"a\0b\n",
            b"\xff\n",
            b"1234567890123456789012345\n",
        ] {
            assert!(prompt_label(input, io::sink()).is_err());
        }
        let mut oversized = Cursor::new([b'x'; 256]);
        assert!(prompt_label(&mut oversized, io::sink()).is_err());
        assert_eq!(oversized.position(), MAX_LABEL_BYTES as u64 + 1);
    }

    #[test]
    fn explicit_labels_and_yes_do_not_prompt() {
        for (supplied, yes, expected) in [
            (None, true, None),
            (Some("desk"), false, Some("desk")),
            (Some("desk"), true, Some("desk")),
        ] {
            let ((), label) = prepare(
                supplied.map(str::to_owned),
                yes,
                || Ok(()),
                || panic!("must not prompt for a supplied label or -y"),
            )
            .unwrap();
            assert_eq!(label.as_deref(), expected);
        }
    }

    #[test]
    fn invalid_supplied_label_stops_before_preflight() {
        let error = prepare(
            Some(String::new()),
            true,
            || -> Result<()> { panic!("must validate the supplied label first") },
            || panic!("must not prompt for a supplied label"),
        )
        .unwrap_err();
        assert!(matches!(
            error.downcast_ref(),
            Some(howdy_next_enrollment::Error::InvalidLabel)
        ));
    }

    #[test]
    fn model_preflight_failures_leave_label_input_unread() {
        use howdy_next_vision::Error;

        let failures: [Box<dyn std::error::Error>; 4] = [
            Error::Assets(io::ErrorKind::NotFound.into()).into(),
            Error::Assets(io::ErrorKind::PermissionDenied.into()).into(),
            Error::Invalid("incompatible face model interface").into(),
            howdy_next_storage::Error::Codec(howdy_next_enrollment::Error::Incompatible).into(),
        ];
        for failure in failures {
            let expected = failure.to_string();
            let mut input = Cursor::new(b"front-door\n");
            let mut output = Vec::new();
            let error = prepare(
                None,
                false,
                || Err::<(), _>(failure),
                || prompt_label(&mut input, &mut output),
            )
            .unwrap_err();
            assert_eq!(error.to_string(), expected);
            assert_eq!(input.position(), 0, "{expected}");
            assert!(output.is_empty(), "{expected}");
        }
    }

    const FRAME: Duration = Duration::from_millis(33);

    /// A unit vector turned by `angle`, so that two of them have the cosine of their difference.
    fn turned(angle: f32) -> Embedding {
        let mut values = [0.; 128];
        (values[0], values[1]) = (angle.cos(), angle.sin());
        Embedding::normalize(values).unwrap()
    }

    /// Run a 30 fps camera whose frame number `n` shows `view(n)`. Returns the time it took too.
    fn film(
        mut view: impl FnMut(u32) -> std::result::Result<Embedding, Obstacle>,
    ) -> (Result<Embedding>, Duration, Vec<Obstacle>) {
        let now = Cell::new(Duration::ZERO);
        let mut frames = 0;
        let mut hints = Vec::new();
        let result = capture(
            || now.get(),
            |remaining| {
                assert_eq!(remaining, LIMIT.saturating_sub(now.get()));
                now.set(now.get() + FRAME);
                frames += 1;
                Ok(frames)
            },
            |frame| Ok(view(frame)),
            |obstacle| hints.push(obstacle),
        );
        (result, now.get(), hints)
    }

    #[test]
    fn a_steady_face_finishes_after_spaced_samples() {
        for (start, flashing) in [(1, false), (300, false), (1, true)] {
            let (result, took, _) = film(|frame| {
                if frame < start {
                    Err(Obstacle::NoFace)
                } else if flashing && frame % 2 == 0 {
                    Err(Obstacle::BlackFrame)
                } else {
                    Ok(turned(0.))
                }
            });
            result.unwrap();
            let took = took.saturating_sub(FRAME * start);
            assert!(
                took >= SAMPLE_INTERVAL * 4 && took < Duration::from_millis(1500),
                "{took:?}"
            );
        }
    }

    #[test]
    fn samples_that_disagree_start_over() {
        // Another face takes over after three samples. None of the first face may count.
        let mut seen = 0;
        let (result, _, _) = film(|_| {
            seen += 1;
            Ok(turned(if seen <= 3 { 0. } else { 1. }))
        });
        assert!(result.unwrap().cosine(&turned(1.)) > 0.999);
        assert_eq!(seen, 3 + 5);

        // A face that never settles is not enrolled, even if a login would accept a cosine of 0.76.
        let mut angle = 0.;
        let (result, took, hints) = film(|_| {
            angle = 0.7 - angle;
            Ok(turned(angle))
        });
        assert!(result.unwrap_err().to_string().contains("hold still"));
        assert!(took >= LIMIT && took <= LIMIT + FRAME);
        assert_eq!(hints, [Obstacle::Unsteady]);
    }

    #[test]
    fn the_most_typical_sample_is_kept() {
        let samples = [0.5, 0.1, 0., -0.1, -0.4].map(turned).to_vec();
        assert!(most_typical(samples).cosine(&turned(0.)) > 0.9999);
    }

    #[test]
    fn the_limit_reports_the_last_obstacle() {
        let all = [
            Obstacle::BlackFrame,
            Obstacle::DarkFrame,
            Obstacle::NoFace,
            Obstacle::SeveralFaces,
            Obstacle::SmallFace,
            Obstacle::DarkFace,
            Obstacle::UnusableFace,
        ];
        for obstacle in all {
            // Dark frames between flashes must not hide the obstacle of the lit ones.
            let (result, _, hints) = film(|frame| {
                Err(if frame % 2 == 0 {
                    Obstacle::BlackFrame
                } else {
                    obstacle
                })
            });
            let error = result.unwrap_err().to_string();
            assert!(error.ends_with(obstacle.advice()), "{error}");
            assert_eq!(hints, [obstacle]);
        }
        // What was wrong at first no longer matters.
        let (result, _, hints) = film(|frame| {
            Err(if frame < 100 {
                Obstacle::SeveralFaces
            } else {
                Obstacle::NoFace
            })
        });
        assert!(
            result
                .unwrap_err()
                .to_string()
                .ends_with(Obstacle::NoFace.advice())
        );
        assert_eq!(hints, [Obstacle::SeveralFaces, Obstacle::NoFace]);
    }

    #[test]
    fn camera_and_inference_failures_end_the_capture() {
        let run_at = |pace: Duration, kind: io::ErrorKind, cause: Option<&str>, frames: u32| {
            let reads = Cell::new(0);
            capture(
                || pace * reads.get(),
                |_| {
                    reads.set(reads.get() + 1);
                    if reads.get() <= frames {
                        return Ok(());
                    }
                    Err(cause
                        .map_or_else(|| kind.into(), |cause| io::Error::new(kind, cause))
                        .into())
                },
                |()| Ok(Err(Obstacle::NoFace)),
                |_| (),
            )
            .unwrap_err()
            .to_string()
        };
        let run = |kind, cause, frames| run_at(Duration::ZERO, kind, cause, frames);
        let timed_out = io::ErrorKind::TimedOut;
        assert!(run(timed_out, None, 0).contains("no frame"));
        assert_eq!(run(timed_out, Some("undecodable"), 0), "undecodable");
        for cause in [None, Some("undecodable")] {
            assert!(run(timed_out, cause, 1).contains("no face detected"));
            // The same after a hint has already shown the obstacle.
            assert!(run_at(HINT_INTERVAL, timed_out, cause, 1).contains("no face detected"));
        }
        assert_eq!(run(io::ErrorKind::Other, Some("unplugged"), 1), "unplugged");

        let error = capture(
            || Duration::ZERO,
            |_| Ok(()),
            |()| Err(VisionError::Invalid("broken model")),
            |_| (),
        );
        assert_eq!(error.unwrap_err().to_string(), "broken model");
    }

    #[test]
    fn only_one_good_face_is_a_sample() {
        let face = |height: f32, embedding| {
            let outline = Outline {
                bounds: [0.3, 0.1, 0.6, 0.1 + height],
                landmarks: [(0.4, 0.2); 5],
                confidence: 0.9,
            };
            (outline, embedding)
        };
        let good = || face(0.5, Ok(turned(0.)));
        for (brightness, faces, expected) in [
            (Brightness::Lit, vec![good()], None),
            // IR lights the face, not the background.
            (Brightness::Dark, vec![good()], None),
            (Brightness::Lit, vec![], Some(Obstacle::NoFace)),
            (Brightness::Dark, vec![], Some(Obstacle::DarkFrame)),
            (
                Brightness::Lit,
                vec![good(), face(0.1, Err(VisionError::UnusableFace))],
                Some(Obstacle::SeveralFaces),
            ),
            (
                Brightness::Lit,
                vec![face(0.19, Ok(turned(0.)))],
                Some(Obstacle::SmallFace),
            ),
            (Brightness::Lit, vec![face(0.21, Ok(turned(0.)))], None),
            (
                Brightness::Lit,
                vec![face(0.5, Err(VisionError::TooDark))],
                Some(Obstacle::DarkFace),
            ),
            (
                Brightness::Lit,
                vec![face(0.5, Err(VisionError::UnusableFace))],
                Some(Obstacle::UnusableFace),
            ),
        ] {
            let result = examine(&brightness, || Ok(faces.into_iter())).unwrap();
            assert_eq!(result.err(), expected);
        }
        let black = examine(
            &Brightness::Black,
            || -> std::result::Result<std::vec::IntoIter<Located>, _> {
                panic!("must not search a black frame")
            },
        );
        assert_eq!(black.unwrap().err(), Some(Obstacle::BlackFrame));
        let broken = face(0.5, Err(VisionError::Invalid("broken model")));
        assert!(examine(&Brightness::Lit, || Ok(vec![broken].into_iter())).is_err());
    }

    #[test]
    fn enroll_rechecks_account_across_all_stages_and_skips_append_on_capture_error() {
        let sample = || Embedding::normalize([1.; 128]).unwrap();
        let uid = Uid::from_raw(1000);

        // Fail at each of the 3 account checks (initial, before capture, under lock).
        for fail_at in [1, 2, 3] {
            let mut checks = 0;
            let mut preflighted = false;
            let mut captured = false;
            let err = enroll_with(
                Some("desk".into()),
                true,
                |expected| {
                    checks += 1;
                    if checks > 1 {
                        assert_eq!(expected, Some(uid));
                    }
                    if checks == fail_at {
                        return Err("account reassigned".into());
                    }
                    Ok(uid)
                },
                None,
                || {
                    preflighted = true;
                    Ok(())
                },
                || unreachable!(),
                |()| {
                    captured = true;
                    Ok(sample())
                },
                |_, _, recheck| {
                    recheck()?;
                    Ok(0)
                },
            )
            .unwrap_err();
            assert!(err.to_string().contains("account reassigned"));
            assert_eq!(preflighted, fail_at > 1);
            assert_eq!(captured, fail_at > 2);
        }

        // The label reaches storage.
        let id = enroll_with(
            Some("desk".into()),
            true,
            |_| Ok(uid),
            None,
            || Ok(()),
            || unreachable!(),
            |()| Ok(sample()),
            |label, _, _| {
                assert_eq!(label.as_deref(), Some("desk"));
                Ok(7)
            },
        );
        assert_eq!(id.unwrap(), 7);

        // Capture failure never invokes append.
        let err = enroll_with(
            Some("desk".into()),
            true,
            |_| Ok(uid),
            None,
            || Ok(()),
            || unreachable!(),
            |()| Err("capture failed".into()),
            |_, _, _| panic!("append must not run after capture failure"),
        )
        .unwrap_err();
        assert_eq!(err.to_string(), "capture failed");
    }
}
