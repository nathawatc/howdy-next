use super::*;
use howdy_next_camera::Camera;
use std::time::Duration;

fn color_ramp(reverse_red: bool) -> RgbImage {
    RgbImage::from_fn(112, 112, |x, y| {
        let (x, y) = (u8::try_from(x).unwrap(), u8::try_from(y).unwrap());
        image::Rgb([if reverse_red { 222 - 2 * x } else { 2 * x }, 2 * y, x + y])
    })
}

/// The template of the most confident face.
fn first(
    pipeline: &Pipeline,
    frame: RgbImage,
    threshold: DarkThreshold,
) -> Result<Option<Embedding>, Error> {
    let mut faces = pipeline.faces(frame, threshold)?;
    faces.next().map(|(_, embedding)| embedding).transpose()
}

#[test]
#[cfg_attr(no_models, ignore = "run cargo xtask dist to get the models")]
fn pinned_inference_extracts_one_synthetic_face() {
    let pipeline = fixtures::pipeline();
    let threshold = DarkThreshold::default();
    let synthetic = synthetic::face();
    let sample = first(&pipeline, synthetic.clone(), threshold)
        .unwrap()
        .expect("offline YuNet detection");
    // Stored enrollments depend on these values. If they move, for example because a model was
    // replaced, PIPELINE_ID must change.
    for (actual, expected) in sample.components().iter().zip([0.071_7, 0.107_7, -0.025_0]) {
        assert!((actual - expected).abs() < 1e-3, "{actual} {expected}");
    }
    // The detector scores this faint face about 0.74, below the limit.
    let faint = image::imageops::contrast(&synthetic, -70.0);
    assert!(first(&pipeline, faint, threshold).unwrap().is_none());
    let scaled =
        image::imageops::resize(&synthetic, 256, 256, image::imageops::FilterType::Triangle);
    let resized = first(&pipeline, scaled, threshold).unwrap().unwrap();
    // Landmark jitter alone gives 0.87 to 0.98 across scales and shifts. This is not a match threshold.
    assert!(sample.cosine(&resized) > 0.8);
    let mut pair = RgbImage::new(640, 320);
    for x in [0, 320] {
        image::imageops::replace(&mut pair, &synthetic, x, 0);
    }
    let faces: Vec<_> = pipeline.faces(pair, threshold).unwrap().collect();
    let mut lefts: Vec<_> = faces.iter().map(|(face, _)| face.bounds[0]).collect();
    lefts.sort_by(f32::total_cmp);
    assert!(
        matches!(lefts[..], [a, b] if a < 0.5 && b > 0.5),
        "{lefts:?}"
    );
    for (_, embedding) in faces {
        assert!(sample.cosine(&embedding.unwrap()) > 0.8);
    }
}

#[test]
#[cfg_attr(no_models, ignore = "run cargo xtask dist to get the models")]
fn pinned_inference() {
    let pipeline = fixtures::pipeline();
    let first_head = pipeline.detector.output_ids()[0];
    for (name, channels) in [("wrong", 1), ("cls_8", 4)] {
        assert!(
            check_node(
                &pipeline.detector,
                first_head,
                name,
                &[Some(1), None, Some(channels)]
            )
            .is_err()
        );
    }
    let threshold = DarkThreshold::default();
    let frame = RgbImage::from_pixel(200, 100, image::Rgb([128; 3]));
    let mut candidate = detect::Candidate {
        score: 0.9,
        bounds: [20.0, 10.0, 120.0, 90.0],
        landmarks: [
            (50.0, 25.0),
            (90.0, 25.0),
            (70.0, 45.0),
            (54.0, 65.0),
            (86.0, 65.0),
        ],
    };
    let (outline, embedding) = pipeline.locate(&frame, &candidate, threshold);
    embedding.unwrap();
    assert_eq!(
        outline,
        Outline {
            bounds: [0.1, 0.1, 0.6, 0.9],
            landmarks: [
                (0.25, 0.25),
                (0.45, 0.25),
                (0.35, 0.45),
                (0.27, 0.65),
                (0.43, 0.65)
            ],
            confidence: 0.9,
        }
    );
    // Moved right until one eye leaves the frame.
    candidate.bounds = [131.0, 10.0, 231.0, 90.0];
    candidate.landmarks = candidate.landmarks.map(|(x, y)| (x + 111.0, y));
    let (_, embedding) = pipeline.locate(&frame, &candidate, threshold);
    assert!(matches!(embedding, Err(Error::UnusableFace)));
    for (width, height) in [(640, 360), (1920, 1080)] {
        assert!(
            first(&pipeline, RgbImage::new(width, height), threshold)
                .unwrap()
                .is_none()
        );
    }
    assert!(first(&pipeline, RgbImage::new(0, 1), threshold).is_err());
    let mut face = RgbImage::from_pixel(112, 112, image::Rgb([31; 3]));
    let relaxed = howdy_next_config::Config::parse(b"[video]\ndark_threshold = 87.5")
        .unwrap()
        .video
        .dark_threshold;
    for lit_pixels in [0, 112 * 14, 112 * 28 - 1, 112 * 28] {
        for pixel in face.pixels_mut().take(lit_pixels) {
            *pixel = image::Rgb([32; 3]);
        }
        if lit_pixels == 112 * 14 {
            pipeline.embed(&face, relaxed).unwrap();
        }
        if lit_pixels < 112 * 28 {
            assert!(matches!(
                pipeline.embed(&face, threshold),
                Err(Error::TooDark)
            ));
        } else {
            pipeline.embed(&face, threshold).unwrap();
        }
    }
    let stricter = DarkThreshold::try_from(74.99).unwrap();
    assert!(matches!(
        pipeline.embed(&face, stricter),
        Err(Error::TooDark)
    ));
    let normal = pipeline.embed(&color_ramp(false), threshold).unwrap();
    let reversed = pipeline.embed(&color_ramp(true), threshold).unwrap();
    // OpenCV 5.1.0 DNN: normalize the sum of the original and mirrored RGB outputs.
    assert!((normal.components()[0] + 0.043_284_7).abs() < 1e-4);
    assert!((reversed.components()[0] + 0.073_125_04).abs() < 1e-4);
    assert!((normal.cosine(&reversed) - 0.958_715_4).abs() < 1e-4);
}

#[test]
#[ignore = "requires consent, a visible face and HOWDY_NEXT_VIDEO_INDEX"]
fn live_inference() {
    let index: u32 = std::env::var("HOWDY_NEXT_VIDEO_INDEX")
        .expect("specify camera index")
        .parse()
        .expect("numeric camera index");
    let pipeline = fixtures::pipeline();
    let device = format!("/dev/video{index}").parse().unwrap();
    let mut camera =
        Camera::open(&device, howdy_next_config::Rotate::Upright).expect("open camera");
    let mut earlier = None;
    for _ in 0..6 {
        let frame = camera.frame(Duration::from_secs(1)).expect("capture frame");
        let vector = match first(&pipeline, frame, DarkThreshold::default()) {
            Ok(Some(vector)) => vector,
            Ok(None) | Err(Error::TooDark) => continue,
            Err(error) => panic!("extract one face: {error}"),
        };
        if let Some(previous) = earlier {
            assert!((-1.0..=1.0).contains(&vector.cosine(&previous)));
            return;
        }
        earlier = Some(vector);
    }
    panic!("fewer than two usable face samples on video{index} in six captures");
}
