use crate::startup::report_filtered;
use std::{
    io::{self, ErrorKind},
    time::{Duration, Instant},
};

use howdy_next_camera::Camera;
use howdy_next_config::{DarkThreshold, MatchThreshold};
use howdy_next_enrollment::{Entry, best_match};
use howdy_next_runtime::Verdict;
use howdy_next_vision::{Brightness, Embedding, Error, Pipeline};
use image::RgbImage;

pub fn scan(
    camera: &mut Camera,
    pipeline: &Pipeline,
    enrollment: &[Entry],
    timeout: Duration,
    thresholds: (DarkThreshold, MatchThreshold),
    end_report: bool,
) -> Verdict {
    let start = Instant::now();
    scan_frames(
        enrollment,
        timeout,
        thresholds,
        || start.elapsed(),
        |remaining| camera.frame(remaining),
        |frame| {
            let faces = pipeline.faces(frame, thresholds.0)?;
            Ok(faces.map(|(_, embedding)| embedding))
        },
        |verdict, text| {
            if reported(verdict, end_report) {
                report_filtered(text);
            }
        },
    )
}

/// Failures are always reported. A match only on request.
fn reported(verdict: Verdict, end_report: bool) -> bool {
    end_report || verdict != Verdict::Match
}

fn abort(report: impl FnOnce(Verdict, &str), error: &Error) -> Verdict {
    report(
        Verdict::Abort,
        &format!("howdy-next-compare: inference: {error}"),
    );
    Verdict::Abort
}

fn scan_frames<F: IntoIterator<Item = Result<Embedding, Error>>>(
    enrollment: &[Entry],
    timeout: Duration,
    (dark_threshold, match_threshold): (DarkThreshold, MatchThreshold),
    mut elapsed: impl FnMut() -> Duration,
    mut capture: impl FnMut(Duration) -> io::Result<RgbImage>,
    mut faces: impl FnMut(RgbImage) -> Result<F, Error>,
    report: impl FnOnce(Verdict, &str),
) -> Verdict {
    if enrollment.is_empty() {
        return Verdict::NoModel;
    }

    let mut saw_light_or_face = false;
    let (mut frames, mut black, mut dark) = (0_u32, 0_u32, 0_u32);
    loop {
        let remaining = timeout.saturating_sub(elapsed());
        if remaining.is_zero() {
            break;
        }
        let frame = match capture(remaining) {
            Ok(frame) if !frame.is_empty() => frame,
            // A cause means every frame was undecodable, not that no face appeared.
            Err(error)
                if error.kind() == ErrorKind::TimedOut
                    && (frames > 0 || error.get_ref().is_none()) =>
            {
                break;
            }
            failed => {
                let cause = failed.map_or_else(|error| error.to_string(), |_| "empty frame".into());
                report(
                    Verdict::InvalidDevice,
                    &format!("howdy-next-compare: camera: {cause}"),
                );
                return Verdict::InvalidDevice;
            }
        };
        frames += 1;
        if elapsed() >= timeout {
            break;
        }

        match Brightness::measure(&frame, dark_threshold) {
            Brightness::Black => {
                black += 1;
                continue;
            }
            Brightness::Dark => dark += 1,
            Brightness::Lit => saw_light_or_face = true,
        }
        if elapsed() >= timeout {
            break;
        }

        let faces = match faces(frame) {
            Ok(faces) => faces,
            Err(error) => return abort(report, &error),
        };
        // Any enrolled face may match; bystanders and unusable faces must not block it.
        for embedding in faces {
            // PAM's darkness diagnostic means detection failed, not that a face was unusable.
            saw_light_or_face = true;
            let embedding = match embedding {
                Ok(embedding) => embedding,
                Err(Error::TooDark | Error::UnusableFace) => continue,
                Err(error) => return abort(report, &error),
            };
            let Some((score, entry)) = best_match(&embedding, enrollment) else {
                return abort(report, &Error::Invalid("empty enrollment"));
            };
            let spent = elapsed();
            if spent >= timeout {
                return Verdict::Timeout;
            }
            if match_threshold.accepts(score) {
                report(
                    Verdict::Match,
                    &format!(
                        "matched enrollment {} in {} ms: score {score:.3}, {frames} frames ({black} black, {dark} dark)",
                        entry.id(),
                        spent.as_millis()
                    ),
                );
                return Verdict::Match;
            }
        }
    }

    if frames == 0 {
        report(
            Verdict::Timeout,
            "howdy-next-compare: camera: no usable frame before the timeout",
        );
    }
    if dark > 0 && !saw_light_or_face {
        Verdict::TooDark
    } else {
        Verdict::Timeout
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use image::Rgb;
    use std::cell::Cell;

    const BUDGET: Duration = Duration::from_secs(4);

    fn frame<const N: usize>(levels: [u8; N]) -> RgbImage {
        let mut image = RgbImage::new(u32::try_from(N).unwrap(), 1);
        for (pixel, level) in image.pixels_mut().zip(levels) {
            *pixel = Rgb([level; 3]);
        }
        image
    }

    fn embedding(axis: usize, value: f32) -> Embedding {
        let mut vector = [0.0; 128];
        vector[axis] = value;
        Embedding::normalize(vector).unwrap()
    }

    fn entry(id: u32, embeddings: Vec<Embedding>) -> Entry {
        Entry::new(id, format!("entry {id}"), 0, embeddings).unwrap()
    }

    #[test]
    fn a_match_is_reported_only_on_request() {
        assert!(reported(Verdict::Match, true));
        assert!(!reported(Verdict::Match, false));
        assert!(reported(Verdict::InvalidDevice, true) && reported(Verdict::InvalidDevice, false));
    }

    #[test]
    fn darkness_counts_only_nonblack_frames_and_only_if_all_are_dark() {
        let enrollment = [entry(0, vec![embedding(0, 1.0)])];
        let default = DarkThreshold::default();
        let threshold = DarkThreshold::try_from(80.0).unwrap();
        let dim = || frame([31, 31, 31, 31, 32]);
        for (limit, frames, expected_inferences, too_dark) in [
            (default, vec![], 0, false),
            (default, vec![frame([31; 5])], 0, false),
            (default, vec![frame([31; 5]), dim()], 1, true),
            (default, vec![dim(), frame([31, 31, 31, 32])], 2, false),
            (threshold, vec![frame([31; 5]), dim()], 1, false),
        ] {
            let no_frames = frames.is_empty();
            let mut frames = frames.into_iter();
            let mut inferences = 0;
            let mut reported = false;
            let verdict = scan_frames(
                &enrollment,
                BUDGET,
                (limit, MatchThreshold::default()),
                || Duration::ZERO,
                |_| frames.next().ok_or_else(|| ErrorKind::TimedOut.into()),
                |_| {
                    inferences += 1;
                    Ok(None)
                },
                |_, text| reported = text.contains("camera: no usable frame"),
            );
            assert_eq!(inferences, expected_inferences);
            assert_eq!(reported, no_frames);
            assert!(if too_dark {
                matches!(verdict, Verdict::TooDark)
            } else {
                matches!(verdict, Verdict::Timeout)
            });
        }
    }

    #[test]
    fn face_exposure_takes_precedence_over_the_background() {
        let enrollment = [entry(0, vec![embedding(0, 1.0)])];
        let dark = || frame([0, 0, 0, 0, 128, 0, 0, 0, 0]);
        let default = DarkThreshold::default();
        let strict = DarkThreshold::try_from(0.0).unwrap();
        for (limit, result, expected) in [
            (default, Ok(None), Verdict::TooDark),
            (default, Ok(Some(Err(Error::TooDark))), Verdict::Timeout),
            (
                default,
                Ok(Some(Err(Error::UnusableFace))),
                Verdict::Timeout,
            ),
            (default, Ok(Some(Ok(embedding(0, 1.0)))), Verdict::Match),
            (strict, Ok(Some(Ok(embedding(0, 1.0)))), Verdict::Match),
        ] {
            let mut frames = [dark(), dark()].into_iter();
            let mut results = [Ok(None), result].into_iter();
            let verdict = scan_frames(
                &enrollment,
                BUDGET,
                (limit, MatchThreshold::default()),
                || Duration::ZERO,
                |_| frames.next().ok_or_else(|| ErrorKind::TimedOut.into()),
                |_| results.next().unwrap(),
                |_, _| {},
            );
            assert_eq!(verdict, expected);
            assert!(results.next().is_none());
        }
    }

    #[test]
    fn any_enrolled_face_matches_its_best_template() {
        let probe = embedding(0, 1.0);
        let enrollment = [
            entry(0, vec![embedding(0, -1.0), embedding(1, 1.0)]),
            entry(1, vec![probe.clone(), embedding(0, -1.0)]),
        ];
        assert!(
            best_match(&probe, &enrollment)
                .is_some_and(|(score, entry)| (score - 1.0).abs() < 1e-6 && entry.id() == 1)
        );
        let mut results = [
            vec![],
            vec![Ok(embedding(2, 1.0)), Err(Error::UnusableFace)],
            vec![
                Err(Error::UnusableFace),
                Err(Error::TooDark),
                Ok(embedding(2, 1.0)),
                Ok(probe),
                Err(Error::Invalid("inference after a match")),
            ],
        ]
        .into_iter();
        assert!(matches!(
            scan_frames(
                &enrollment,
                BUDGET,
                (DarkThreshold::default(), MatchThreshold::default()),
                || Duration::ZERO,
                |_| Ok(frame([128; 5])),
                |_| Ok(results.next().unwrap()),
                |_, _| {},
            ),
            Verdict::Match
        ));
        assert!(results.next().is_none());
    }

    #[test]
    fn scans_until_a_score_reaches_the_threshold() {
        let probe = |score: f32| {
            let mut vector = [0.0; 128];
            vector[0] = score;
            vector[1] = score.mul_add(-score, 1.0).sqrt();
            Embedding::normalize(vector).unwrap()
        };
        let enrollment = [entry(0, vec![embedding(0, 1.0)])];
        for (threshold, scores, expected) in [
            (0.65, vec![-1.0, 0.0, 0.649], Verdict::Timeout),
            (0.65, vec![0.0, 0.651, 0.0], Verdict::Match),
            (0.7, vec![0.0, 0.651, 0.0], Verdict::Timeout),
        ] {
            // Dark frames with a face are not a darkness failure.
            let mut frames = scores.iter().map(|_| frame([31, 31, 31, 31, 32]));
            let mut probes = scores.iter().copied().map(probe);
            let mut reported = None;
            let verdict = scan_frames(
                &enrollment,
                BUDGET,
                (
                    DarkThreshold::default(),
                    MatchThreshold::try_from(threshold).unwrap(),
                ),
                || Duration::ZERO,
                |_| frames.next().ok_or_else(|| ErrorKind::TimedOut.into()),
                |_| Ok(probes.next().map(Ok)),
                |_, text| reported = Some(text.to_owned()),
            );
            assert_eq!(verdict, expected);
            assert_eq!(
                reported.as_deref(),
                (expected == Verdict::Match).then_some(
                    "matched enrollment 0 in 0 ms: score 0.651, 2 frames (0 black, 2 dark)"
                )
            );
        }
    }

    #[test]
    fn no_enrollment_device_errors_and_inference_errors_are_distinct() {
        assert!(matches!(
            scan_frames(
                &[],
                BUDGET,
                (DarkThreshold::default(), MatchThreshold::default()),
                || Duration::ZERO,
                |_| panic!(),
                |_| -> Result<Option<_>, _> { panic!() },
                |_, _| {},
            ),
            Verdict::NoModel
        ));
        let enrollment = [entry(0, vec![embedding(0, 1.0)])];
        for (invalid, cause) in [
            (Err(ErrorKind::InvalidData.into()), "camera: invalid data"),
            (
                Err(io::Error::new(
                    ErrorKind::TimedOut,
                    "every frame was undecodable",
                )),
                "camera: every frame was undecodable",
            ),
            (Ok(RgbImage::new(0, 0)), "camera: empty frame"),
        ] {
            let mut invalid = Some(invalid);
            let mut reported = None;
            assert!(matches!(
                scan_frames(
                    &enrollment,
                    BUDGET,
                    (DarkThreshold::default(), MatchThreshold::default()),
                    || Duration::ZERO,
                    |_| invalid.take().unwrap(),
                    |_| -> Result<Option<_>, _> { panic!() },
                    |verdict, text| reported = Some((verdict, text.to_owned())),
                ),
                Verdict::InvalidDevice
            ));
            let text = format!("howdy-next-compare: {cause}");
            assert_eq!(reported, Some((Verdict::InvalidDevice, text)));
        }
        // Once a frame was usable, a later decoding error is only a timeout.
        let undecodable = || io::Error::new(ErrorKind::TimedOut, "undecodable");
        let mut frames = [Ok(frame([128; 5])), Err(undecodable())].into_iter();
        let verdict = scan_frames(
            &enrollment,
            BUDGET,
            (DarkThreshold::default(), MatchThreshold::default()),
            || Duration::ZERO,
            |_| frames.next().unwrap(),
            |_| Ok(None),
            |_, text| panic!("{text}"),
        );
        assert_eq!(verdict, Verdict::Timeout);
        for in_face in [false, true] {
            let error = || Error::Invalid("bad inference output");
            let mut reported = None;
            assert!(matches!(
                scan_frames(
                    &enrollment,
                    BUDGET,
                    (DarkThreshold::default(), MatchThreshold::default()),
                    || Duration::ZERO,
                    |_| Ok(frame([128; 5])),
                    |_| if in_face {
                        Ok(Some(Err(error())))
                    } else {
                        Err(error())
                    },
                    |verdict, text| reported = Some((verdict, text.to_owned())),
                ),
                Verdict::Abort
            ));
            let text = "howdy-next-compare: inference: bad inference output".to_owned();
            assert_eq!(reported, Some((Verdict::Abort, text)));
        }
    }

    #[test]
    fn passes_remaining_budget_and_discards_late_frames_and_scores() {
        let enrollment = [entry(0, vec![embedding(0, 1.0)])];
        let spent = Duration::from_secs(1);
        for expires_in_capture in [true, false] {
            let elapsed = Cell::new(spent);
            let mut first_inference = true;
            assert!(matches!(
                scan_frames(
                    &enrollment,
                    BUDGET,
                    (DarkThreshold::default(), MatchThreshold::default()),
                    || elapsed.get(),
                    |remaining| {
                        assert_eq!(remaining, BUDGET.checked_sub(spent).unwrap());
                        if expires_in_capture {
                            elapsed.set(BUDGET);
                        }
                        Ok(frame([0, 0, 0, 0, 128]))
                    },
                    |_| {
                        assert!(!expires_in_capture);
                        if first_inference {
                            first_inference = false;
                            return Ok(None);
                        }
                        elapsed.set(BUDGET);
                        Ok(Some(Ok(embedding(0, 1.0))))
                    },
                    |_, _| {},
                ),
                Verdict::Timeout
            ));
        }
    }
}
