use howdy_next_enrollment::{MAX_LABEL_BYTES, validate_label};
use howdy_next_files::UserName;
use howdy_next_storage::Store;
use howdy_next_vision::{Brightness, Embedding, Error as VisionError, Pipeline};
use nix::unistd::Uid;
use std::{
    io::{self, BufRead, Write},
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

use super::Result;

const MAX_FRAMES: usize = 60;

const CAPTURE_TIMEOUT: &str = "enrollment capture timed out";
const BLACK_FRAMES: &str = "camera returned only black frames; check the camera or IR emitter";
const DARK_FRAMES: &str = "camera image is too dark for enrollment";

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
                video.timeout,
                video.warn_no_device,
                video.dark_threshold,
                Pipeline::installed()?,
            ))
        },
        || prompt_label(io::stdin().lock(), io::stderr().lock()),
        |(device, rotate, timeout, warn, dark_threshold, pipeline)| {
            {
                let mut err = io::stderr().lock();
                writeln!(
                    err,
                    "Neither RGB nor IR proves liveness. Keep password fallback available."
                )?;
                writeln!(
                    err,
                    "Enrolling {:?}. Only the person being enrolled should look into the camera.",
                    user.as_str()
                )?;
                err.flush()?;
            }
            let mut camera = super::open_camera(&device, rotate, warn)?;
            let start = Instant::now();
            capture(
                timeout,
                || start.elapsed(),
                |remaining| Ok(camera.frame(remaining)?),
                |frame| Brightness::measure(frame, dark_threshold),
                |frame| pipeline.extract(frame, dark_threshold),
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

fn capture<F>(
    timeout: Duration,
    mut elapsed: impl FnMut() -> Duration,
    mut read_frame: impl FnMut(Duration) -> Result<F>,
    mut brightness: impl FnMut(&F) -> Brightness,
    mut extract: impl FnMut(F) -> std::result::Result<Option<Embedding>, VisionError>,
) -> Result<Embedding> {
    let mut captured = false;
    let mut saw_black = false;
    let mut saw_dark_frame = false;
    let mut saw_lit_frame = false;
    let mut unusable_face = None;
    let mut timed_out = false;
    for _ in 0..MAX_FRAMES {
        let Some(remaining) = timeout
            .checked_sub(elapsed())
            .filter(|time| !time.is_zero())
        else {
            timed_out = true;
            break;
        };
        let frame = match read_frame(remaining) {
            Ok(frame) => frame,
            // A cause on the first read means every frame was undecodable; report it.
            Err(error)
                if error.downcast_ref::<io::Error>().is_some_and(|e| {
                    e.kind() == io::ErrorKind::TimedOut && (captured || e.get_ref().is_none())
                }) =>
            {
                timed_out = true;
                break;
            }
            Err(error) => return Err(error),
        };
        captured = true;
        if elapsed() >= timeout {
            timed_out = true;
            break;
        }
        match brightness(&frame) {
            Brightness::Black => {
                saw_black = true;
                continue;
            }
            Brightness::Dark => saw_dark_frame = true,
            Brightness::Lit => saw_lit_frame = true,
        }
        let embedding = match extract(frame) {
            Ok(embedding) => embedding,
            Err(error @ (VisionError::TooDark | VisionError::UnusableFace)) => {
                unusable_face = Some(error);
                None
            }
            Err(error) => return Err(error.into()),
        };
        // Inference is synchronous: reject a late result rather than enrolling it.
        if elapsed() >= timeout {
            if embedding.is_some() {
                return Err(CAPTURE_TIMEOUT.into());
            }
            timed_out = true;
            break;
        }
        if let Some(embedding) = embedding {
            return Ok(embedding);
        }
    }
    if let Some(error) = unusable_face {
        return Err(error.into());
    }
    if !saw_lit_frame && saw_dark_frame {
        return Err(DARK_FRAMES.into());
    }
    if saw_black && !saw_dark_frame && !saw_lit_frame {
        return Err(BLACK_FRAMES.into());
    }
    if timed_out {
        return Err(CAPTURE_TIMEOUT.into());
    }
    Err(format!("no face detected in {MAX_FRAMES} frames").into())
}

#[cfg(test)]
mod tests {
    use super::*;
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

    #[test]
    fn capture_retries_no_face_and_stops_at_the_first_sample_or_frame_limit() {
        let timeout = Duration::from_secs(4);
        for (face_at, expected_frames) in [(Some(3), 3), (None, MAX_FRAMES)] {
            let mut frames = 0;
            let result = capture(
                timeout,
                || Duration::ZERO,
                |remaining| {
                    assert_eq!(remaining, timeout);
                    frames += 1;
                    Ok(frames)
                },
                |_| Brightness::Lit,
                |n| Ok((face_at == Some(n)).then(|| Embedding::normalize([1.; 128]).unwrap())),
            );
            assert_eq!(result.is_ok(), face_at.is_some());
            assert_eq!(frames, expected_frames);
        }
    }

    #[test]
    fn capture_retries_dark_faces_and_reports_dark_exhaustion() {
        let timeout = Duration::from_secs(4);
        for recover in [false, true] {
            let mut frames = 0;
            let result = capture(
                timeout,
                || Duration::ZERO,
                |_| Ok(()),
                |()| Brightness::Dark,
                |()| {
                    frames += 1;
                    if recover && frames == 2 {
                        Ok(Embedding::normalize([1.; 128]))
                    } else {
                        Err(VisionError::TooDark)
                    }
                },
            );
            if recover {
                result.unwrap();
                assert_eq!(frames, 2);
            } else {
                assert!(matches!(
                    result.unwrap_err().downcast_ref(),
                    Some(VisionError::TooDark)
                ));
                assert_eq!(frames, MAX_FRAMES);
            }
        }
    }

    #[test]
    fn capture_classifies_black_dark_and_lit_ir_streams_across_limits_and_timeouts() {
        let timeout = Duration::from_secs(4);

        // Black-only over MAX_FRAMES and timeout-before-MAX_FRAMES: 0 extract calls.
        for stop_on_timeout in [false, true] {
            let mut reads = 0;
            let mut extracts = 0;
            let err = capture(
                timeout,
                || Duration::ZERO,
                |_| {
                    reads += 1;
                    if stop_on_timeout && reads == 4 {
                        Err(io::Error::from(io::ErrorKind::TimedOut).into())
                    } else {
                        Ok(())
                    }
                },
                |()| Brightness::Black,
                |()| {
                    extracts += 1;
                    Ok(None)
                },
            )
            .unwrap_err();
            assert_eq!(extracts, 0);
            assert_eq!(err.to_string(), BLACK_FRAMES);
        }

        // Dark-no-detect reports DARK_FRAMES (both MAX_FRAMES and timeout-before-60).
        for stop_on_timeout in [false, true] {
            let mut reads = 0;
            let err = capture(
                timeout,
                || Duration::ZERO,
                |_| {
                    reads += 1;
                    if stop_on_timeout && reads == 4 {
                        Err(io::Error::from(io::ErrorKind::TimedOut).into())
                    } else {
                        Ok(())
                    }
                },
                |()| Brightness::Dark,
                |()| Ok(None),
            )
            .unwrap_err();
            assert_eq!(err.to_string(), DARK_FRAMES);
        }

        // Mixed dark+lit no-detect reports ordinary no-face (not DARK_FRAMES).
        let mut reads = 0;
        let err = capture(
            timeout,
            || Duration::ZERO,
            |_| {
                reads += 1;
                Ok(reads)
            },
            |&n| {
                if n == 1 {
                    Brightness::Lit
                } else {
                    Brightness::Dark
                }
            },
            |_| Ok(None),
        )
        .unwrap_err();
        assert!(err.to_string().contains("no face detected"));

        // Some black frames among dark ones still mean that the image is too dark.
        let mut reads = 0;
        let err = capture(
            timeout,
            || Duration::ZERO,
            |_| {
                reads += 1;
                Ok(reads)
            },
            |&n| {
                if n == 1 {
                    Brightness::Black
                } else {
                    Brightness::Dark
                }
            },
            |_| Ok(None),
        )
        .unwrap_err();
        assert_eq!(err.to_string(), DARK_FRAMES);
    }

    #[test]
    fn capture_skips_black_enrolls_lit_ir_face_and_normalizes_zero_frame_timeout() {
        let timeout = Duration::from_secs(4);
        let sample = || Embedding::normalize([1.; 128]).unwrap();

        // Black then valid face skips black without calling extract on black frames.
        let mut reads = 0;
        let mut extracts = 0;
        capture(
            timeout,
            || Duration::ZERO,
            |_| {
                reads += 1;
                Ok(reads)
            },
            |&n| {
                if n <= 2 {
                    Brightness::Black
                } else {
                    Brightness::Lit
                }
            },
            |_| {
                extracts += 1;
                Ok(Some(sample()))
            },
        )
        .unwrap();
        assert_eq!((reads, extracts), (3, 1));

        // Dark background with a lit IR face still runs extract and enrolls.
        capture(
            timeout,
            || Duration::ZERO,
            |_| Ok(()),
            |()| Brightness::Dark,
            |()| Ok(Some(sample())),
        )
        .unwrap();

        // Zero-frame TimedOut returns CAPTURE_TIMEOUT.
        let err = capture(
            timeout,
            || Duration::ZERO,
            |_| -> Result<()> { Err(io::Error::from(io::ErrorKind::TimedOut).into()) },
            |()| unreachable!(),
            |()| unreachable!(),
        )
        .unwrap_err();
        assert_eq!(err.to_string(), CAPTURE_TIMEOUT);
    }

    #[test]
    fn capture_rejects_late_frames_and_embeddings() {
        let timeout = Duration::from_secs(4);
        for (late_read, tone) in [
            (true, Brightness::Lit),
            (false, Brightness::Lit),
            (false, Brightness::Dark),
        ] {
            let elapsed = Cell::new(Duration::from_secs(1));
            let error = capture(
                timeout,
                || elapsed.get(),
                |remaining| {
                    assert_eq!(remaining, Duration::from_secs(3));
                    if late_read {
                        elapsed.set(timeout);
                    }
                    Ok(())
                },
                |()| match tone {
                    Brightness::Black => Brightness::Black,
                    Brightness::Dark => Brightness::Dark,
                    Brightness::Lit => Brightness::Lit,
                },
                |()| {
                    assert!(!late_read, "must not run inference on a late frame");
                    elapsed.set(timeout);
                    Ok(Embedding::normalize([1.; 128]))
                },
            )
            .unwrap_err();
            assert_eq!(error.to_string(), CAPTURE_TIMEOUT);
        }
        assert!(
            capture(
                timeout,
                || timeout,
                |_| -> Result<()> { panic!("expired") },
                |()| unreachable!(),
                |()| unreachable!()
            )
            .is_err()
        );
    }

    #[test]
    fn capture_retries_unusable_faces_and_reports_undecodable_streams() {
        let run = |recover: bool| {
            let mut frames = 0;
            capture(
                Duration::from_secs(4),
                || Duration::ZERO,
                |_| Ok(()),
                |()| Brightness::Lit,
                |()| {
                    frames += 1;
                    if recover && frames > 1 {
                        Ok(Embedding::normalize([1.; 128]))
                    } else {
                        Err(VisionError::UnusableFace)
                    }
                },
            )
        };
        assert!(run(true).is_ok());
        assert!(matches!(
            run(false).unwrap_err().downcast_ref(),
            Some(VisionError::UnusableFace)
        ));
        let error = capture(
            Duration::from_secs(4),
            || Duration::ZERO,
            |_| -> Result<()> {
                Err(io::Error::new(io::ErrorKind::TimedOut, "undecodable").into())
            },
            |()| unreachable!(),
            |()| unreachable!(),
        )
        .unwrap_err();
        assert_eq!(error.to_string(), "undecodable");
    }

    #[test]
    fn capture_does_not_retry_read_or_inference_errors() {
        let timeout = Duration::from_secs(4);
        let read_error = capture(
            timeout,
            || Duration::ZERO,
            |_| -> Result<()> { Err(io::Error::from(io::ErrorKind::InvalidData).into()) },
            |()| unreachable!(),
            |()| panic!("must not infer after a read failure"),
        )
        .unwrap_err();
        assert_eq!(
            read_error.downcast::<io::Error>().unwrap().kind(),
            io::ErrorKind::InvalidData
        );

        let mut reads = 0;
        let error = capture(
            timeout,
            || Duration::ZERO,
            |_| {
                reads += 1;
                Ok(())
            },
            |()| Brightness::Lit,
            |()| Err(VisionError::MultipleFaces),
        )
        .unwrap_err();
        assert!(matches!(
            error.downcast_ref(),
            Some(howdy_next_vision::Error::MultipleFaces)
        ));
        assert_eq!(reads, 1);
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
