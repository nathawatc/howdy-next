use super::Error;
use fast_image_resize::{FilterType, ResizeAlg, ResizeOptions, Resizer};
use image::RgbImage;
use rten::Model;
use rten_tensor::NdTensor;

type Landmarks = [(f32, f32); 5];
pub const STRIDES: [u16; 3] = [8, 16, 32];
const MIN_CONFIDENCE: f32 = 0.8845;
const IOU_THRESHOLD: f32 = 0.3;

fn detector_size(width: u32, height: u32) -> Result<(usize, usize), Error> {
    let pad = |n: u32| {
        n.checked_next_multiple_of(32)
            .ok_or(Error::Invalid("YuNet input size overflow"))
    };
    let (w, h) = (pad(width)? as usize, pad(height)? as usize);
    if !(1..=1280 * 736).contains(&w.saturating_mul(h)) {
        return Err(Error::Invalid("unsupported padded YuNet input size"));
    }
    Ok((w, h))
}

pub fn working_frame(frame: RgbImage) -> Result<RgbImage, Error> {
    const HEIGHT: u32 = 320;
    let (width, height) = frame.dimensions();
    // An empty frame must reach the size check, not the resizer.
    if width == 0 || height <= HEIGHT {
        detector_size(width, height)?;
        return Ok(frame);
    }
    let scaled_width =
        ((u64::from(width) * u64::from(HEIGHT) + u64::from(height) / 2) / u64::from(height)).max(1);
    let scaled_width =
        u32::try_from(scaled_width).map_err(|_| Error::Invalid("YuNet input size overflow"))?;
    detector_size(scaled_width, HEIGHT)?;
    let mut resized = RgbImage::new(scaled_width, HEIGHT);
    Resizer::new().resize(
        &frame,
        &mut resized,
        &ResizeOptions::new().resize_alg(ResizeAlg::Convolution(FilterType::Bilinear)),
    )?;
    Ok(resized)
}

/// Bounds are the left, top, right and bottom edges.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Candidate {
    pub score: f32,
    pub bounds: [f32; 4],
    pub landmarks: Landmarks,
}

fn bounds(
    [x, y, log_w, log_h]: [f32; 4],
    column: f32,
    row: f32,
    stride: f32,
) -> Result<[f32; 4], Error> {
    // YuNet regresses cell-relative center offsets and log dimensions, not corners.
    let (w, h) = (log_w.exp() * stride, log_h.exp() * stride);
    let left = (column + x).mul_add(stride, -w / 2.0);
    let top = (row + y).mul_add(stride, -h / 2.0);
    let rect = [left, top, left + w, top + h];
    if w < 1.0 || h < 1.0 || !rect.iter().all(|v| v.abs() <= f32::from(u16::MAX)) {
        return Err(Error::Invalid("invalid YuNet face box"));
    }
    Ok(rect)
}

fn iou(left: [f32; 4], right: [f32; 4]) -> f32 {
    let width = (left[2].min(right[2]) - left[0].max(right[0])).max(0.0);
    let height = (left[3].min(right[3]) - left[1].max(right[1])).max(0.0);
    let intersection = width * height;
    let area = |b: [f32; 4]| (b[2] - b[0]) * (b[3] - b[1]);
    intersection / (area(left) + area(right) - intersection)
}

fn confidence(class: f32, object: f32) -> Result<f32, Error> {
    if !(0.0..=1.0).contains(&class) || !(0.0..=1.0).contains(&object) {
        return Err(Error::Invalid("invalid YuNet probability"));
    }
    Ok((class * object).sqrt())
}

fn agrees(a: &Landmarks, b: &Landmarks) -> bool {
    // An overlapping proposal must still place each feature closest to its counterpart.
    a.iter().enumerate().all(|(i, &(x, y))| {
        let distance = |(u, v): (f32, f32)| (x - u).hypot(y - v);
        let matched = distance(b[i]);
        b.iter()
            .enumerate()
            .all(|(j, &point)| i == j || matched < distance(point))
    })
}

/// Keep the best proposal for each face, most confident first.
fn distinct(mut candidates: Vec<Candidate>) -> Vec<Candidate> {
    candidates.sort_by(|a, b| b.score.total_cmp(&a.score));
    let mut faces: Vec<Candidate> = Vec::new();
    for c in candidates {
        // Only a kept face suppresses proposals, so jitter between suppressed ones is harmless.
        if !faces.iter().any(|face| {
            iou(face.bounds, c.bounds) > IOU_THRESHOLD
                && agrees(&face.landmarks, &c.landmarks)
                && agrees(&c.landmarks, &face.landmarks)
        }) {
            faces.push(c);
        }
    }
    faces
}

/// Every face in frame pixels, most confident first.
pub fn detect(model: &Model, frame: &RgbImage) -> Result<Vec<Candidate>, Error> {
    let (width, height) = detector_size(frame.width(), frame.height())?;
    let mut input = NdTensor::<f32, 4>::zeros([1, 3, height, width]);
    for (x, y, pixel) in frame.enumerate_pixels() {
        for (channel, value) in pixel.0.into_iter().rev().enumerate() {
            input[[0, channel, y as usize, x as usize]] = f32::from(value);
        }
    }
    let output_ids = model.output_ids();
    let outputs = model.run(
        vec![(model.node_id("input")?, input.into())],
        output_ids,
        None,
    )?;
    let mut candidates = Vec::new();
    for (level, stride) in STRIDES.into_iter().enumerate() {
        let columns = width / usize::from(stride);
        let cells = columns * (height / usize::from(stride));
        // Pipeline::load verifies the pinned head order before any frame is processed.
        let head = |group: usize, channels| {
            let output = outputs
                .get(group * STRIDES.len() + level)
                .ok_or(Error::Invalid("missing YuNet output head"))?;
            super::validated_output(output, &[1, cells, channels])
        };
        let class = head(0, 1)?;
        let object = head(1, 1)?;
        let boxes = head(2, 4)?;
        let points = head(3, 10)?;
        let stride = f32::from(stride);
        for i in 0..cells {
            let score = confidence(class[[0, i, 0]], object[[0, i, 0]])?;
            if score < MIN_CONFIDENCE {
                continue;
            }
            let coordinate = |n| {
                u16::try_from(n)
                    .map(f32::from)
                    .map_err(|_| Error::Invalid("invalid YuNet grid"))
            };
            let (column, row) = (coordinate(i % columns)?, coordinate(i / columns)?);
            let rect = bounds(
                std::array::from_fn(|j| boxes[[0, i, j]]),
                column,
                row,
                stride,
            )?;
            let landmarks = std::array::from_fn(|k| {
                (
                    (column + points[[0, i, 2 * k]]) * stride,
                    (row + points[[0, i, 2 * k + 1]]) * stride,
                )
            });
            candidates.push(Candidate {
                score,
                bounds: rect,
                landmarks,
            });
        }
    }
    Ok(distinct(candidates))
}

impl Candidate {
    /// Whether five separate landmarks lie on the part of the box inside the frame.
    pub fn in_view(&self, (width, height): (f32, f32)) -> bool {
        let [left, top, right, bottom] = self.bounds;
        let xs = left.max(0.0)..right.min(width);
        let ys = top.max(0.0)..bottom.min(height);
        self.landmarks.iter().enumerate().all(|(i, point)| {
            xs.contains(&point.0) && ys.contains(&point.1) && !self.landmarks[..i].contains(point)
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn preserves_rgb_and_applies_height_budget() {
        let color = image::Rgb([17, 93, 211]);
        for (size, expected) in [
            ((3840, 2160), (569, 320)),
            ((1920, 1080), (569, 320)),
            ((1280, 720), (569, 320)),
            ((640, 360), (569, 320)),
            ((480, 640), (240, 320)),
            ((1, 800), (1, 320)),
            ((112, 112), (112, 112)),
        ] {
            let frame = working_frame(RgbImage::from_pixel(size.0, size.1, color)).unwrap();
            assert_eq!(frame.dimensions(), expected);
            assert!(frame.pixels().all(|pixel| *pixel == color));
        }
        for size in [(0, 32), (32, 0), (0, 400), (4096, 320), (8192, 400)] {
            assert!(working_frame(RgbImage::new(size.0, size.1)).is_err());
        }
        for size in [(0, 32), (32, 0), (1281, 720), (1280, 737), (u32::MAX, 1)] {
            assert!(detector_size(size.0, size.1).is_err());
        }
    }

    /// Stored enrollments depend on this filter. If the values move, `PIPELINE_ID` must change.
    #[test]
    fn shrinking_blends_neighboring_rows() {
        let mut frame = RgbImage::new(1, 640);
        frame.put_pixel(0, 320, image::Rgb([240; 3]));
        let frame = working_frame(frame).unwrap();
        let rows: Vec<_> = (158..=161).map(|y| frame.get_pixel(0, y)[0]).collect();
        assert_eq!(rows, [0, 30, 90, 0]);
    }

    #[test]
    fn decodes_log_dimensions_and_rejects_degenerate_boxes() {
        let rect = bounds([0.5, 0.0, 2.0_f32.ln(), 0.0], 2.0, 1.0, 8.0).unwrap();
        for (actual, expected) in rect.into_iter().zip([12., 4., 28., 12.]) {
            assert!((actual - expected).abs() < 1e-5);
        }
        for value in [f32::NAN, f32::MAX, -100., -3.] {
            assert!(bounds([0., 0., value, 0.], 0., 0., 8.).is_err());
        }
    }

    #[test]
    fn rejects_invalid_probabilities_and_off_frame_boxes() {
        for bad in [-0.1, 1.2, f32::NAN] {
            assert!(confidence(bad, 1.).is_err());
            assert!(confidence(1., bad).is_err());
        }
        let points = [(3., 3.), (7., 3.), (5., 5.), (3., 7.), (7., 7.)];
        let in_view = |bounds, landmarks| {
            let score = 0.9;
            Candidate {
                score,
                bounds,
                landmarks,
            }
            .in_view((10., 10.))
        };
        assert!(in_view([-1., -1., 9., 9.], points));
        assert!(!in_view([1., 1., 9., 9.], [(5., 5.); 5]));
        // The box still holds a landmark that has left the frame.
        for outside in [(-1., 5.), (10., 5.), (5., -1.), (5., 10.)] {
            let mut points = points;
            points[0] = outside;
            assert!(!in_view([-9., -9., 19., 19.], points), "{outside:?}");
        }
        assert!(!in_view(
            [1., 1., 9., 9.],
            points.map(|(x, _)| (x, f32::NAN))
        ));
        for rect in [
            [1., 1., 4., 4.],
            [-10., 0., 0., 10.],
            [10., 0., 20., 10.],
            [0., 10., 10., 20.],
            [0., -10., 10., 0.],
        ] {
            assert!(!in_view(rect, points));
        }
    }

    #[test]
    fn keeps_the_best_proposal_for_each_face() {
        let candidate = |score, x| Candidate {
            score,
            bounds: [x, 0., x + 13., 10.],
            landmarks: [
                (x + 3., 2.),
                (x + 9., 2.),
                (x + 6., 5.),
                (x + 4., 8.),
                (x + 8., 8.),
            ],
        };
        assert_eq!(distinct(Vec::new()), []);
        let (best, jitter) = (candidate(0.95, 0.), candidate(0.9, 1.));
        assert_eq!(distinct(vec![jitter, best]), [best]);
        for x in [4., 7., 20.] {
            let other = candidate(0.92, x);
            assert_eq!(distinct(vec![jitter, other, best]), [best, other]);
        }
        // Equal landmarks: the shared area decides, just above and below the limit.
        for (height, kept) in [(3.1, 1), (2.9, 2)] {
            let mut other = candidate(0.9, 0.);
            other.bounds[3] = height;
            assert_eq!(distinct(vec![best, other]).len(), kept, "{height}");
        }
        // One landmark is nearest to its counterpart in only one direction.
        let mut moved = candidate(0.9, 0.);
        moved.landmarks[0].0 = 6.5;
        assert!(agrees(&best.landmarks, &moved.landmarks));
        assert_eq!(distinct(vec![best, moved]).len(), 2);
        moved.score = 0.99;
        assert_eq!(distinct(vec![best, moved]).len(), 2);
    }
}
