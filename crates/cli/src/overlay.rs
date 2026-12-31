//! Diagnostics drawn onto preview frames.
use crate::diagnostics::Report;
use font8x8::UnicodeFonts;
use howdy_next_vision::Outline;
use image::{Pixel, Rgb, RgbImage};
use imageproc::{
    drawing::{draw_filled_circle_mut, draw_filled_rect_mut, draw_hollow_rect_mut},
    rect::Rect,
};
use std::time::{Duration, Instant};

const GREEN: Rgb<u8> = Rgb([0, 230, 0]);
const RED: Rgb<u8> = Rgb([255, 70, 70]);
const YELLOW: Rgb<u8> = Rgb([255, 255, 0]);
const WHITE: Rgb<u8> = Rgb([255; 3]);
const GLYPH: i32 = 8;
const LINE: i32 = 10;

/// What the preview has shown so far.
#[derive(Default)]
pub struct Stats {
    pub resolution: (u32, u32),
    pub inference: Duration,
    frames: u32,
    fps: u32,
    second: Option<(Instant, u32)>,
}

impl Stats {
    /// Count a shown frame. The rate is the number shown in the last full second.
    pub fn count(&mut self, now: Instant) {
        self.frames += 1;
        let (start, shown) = self.second.get_or_insert((now, 0));
        *shown += 1;
        if now.duration_since(*start) >= Duration::from_secs(1) {
            self.fps = *shown;
            self.second = Some((now, 0));
        }
    }
}

/// Keep text legible on frames larger than a typical 360-line IR stream.
fn scale(frame: &RgbImage) -> i32 {
    i32::try_from(frame.height() / 360).unwrap_or(1).max(1)
}

fn width(text: &str, scale: i32) -> i32 {
    i32::try_from(text.chars().count()).unwrap_or(i32::MAX / 64) * GLYPH * scale
}

fn size(frame: &RgbImage) -> (i32, i32) {
    let side = |n: u32| i32::try_from(n).unwrap_or(i32::MAX);
    (side(frame.width()), side(frame.height()))
}

fn put(frame: &mut RgbImage, x: i32, y: i32, color: Rgb<u8>) {
    if let (Ok(x), Ok(y)) = (u32::try_from(x), u32::try_from(y))
        && let Some(pixel) = frame.get_pixel_mut_checked(x, y)
    {
        *pixel = color;
    }
}

/// Draw shadowed text, clipped to the frame. The font covers only Latin letters.
fn text(frame: &mut RgbImage, (x, y): (i32, i32), color: Rgb<u8>, text: &str) {
    let scale = scale(frame);
    for (offset, color) in [(scale, Rgb([0; 3])), (0, color)] {
        let mut left = x + offset;
        for letter in text.chars() {
            let glyph = font8x8::BASIC_FONTS
                .get(letter)
                .or_else(|| font8x8::LATIN_FONTS.get(letter))
                .or_else(|| font8x8::BASIC_FONTS.get('?'))
                .unwrap_or_default();
            for (row, bits) in (0..).zip(glyph) {
                for column in (0..GLYPH).filter(|column| bits >> column & 1 == 1) {
                    for (dx, dy) in (0..scale).flat_map(|dy| (0..scale).map(move |dx| (dx, dy))) {
                        let (px, py) = (left + column * scale + dx, y + offset + row * scale + dy);
                        put(frame, px, py, color);
                    }
                }
            }
            left += GLYPH * scale;
        }
    }
}

pub fn draw(frame: &mut RgbImage, report: &Report, stats: &Stats) {
    let unit = scale(frame);
    let (right, bottom) = size(frame);
    // Read the brightness before drawing over it.
    let bars = histogram(frame);
    for face in &report.faces {
        let color = if face.matched { GREEN } else { RED };
        outline(frame, face.outline, color);
        caption(frame, face.outline, color, &face.caption);
    }
    if report.faces.is_empty() {
        // The title carries this too, but some desktops hide it.
        text(
            frame,
            (4 * unit, bottom - 6 * LINE * unit),
            RED,
            &report.text,
        );
    }
    for (index, percent) in (0..).zip(bars) {
        let height = (percent * unit / 2).max(1).unsigned_abs();
        let bar = Rect::at((10 + 10 * index) * unit, 10 * unit)
            .of_size((9 * unit).unsigned_abs(), height);
        draw_filled_rect_mut(frame, bar, Rgb([0, 200, 0]));
    }
    let (label, color) = if report.dark {
        ("DARK FRAME", RED)
    } else {
        ("SCAN FRAME", GREEN)
    };
    let corner = right - width(label, unit) - 4 * unit;
    text(frame, (corner, 4 * unit), color, label);
    for (line, content) in (1..).zip([
        format!("RESOLUTION: {}x{}", stats.resolution.0, stats.resolution.1),
        format!("FPS: {}", stats.fps),
        format!("FRAMES: {}", stats.frames),
        format!("INFERENCE: {}ms", stats.inference.as_millis()),
        "BACKEND: RTen YuNet/MobileFaceNet".into(),
    ]) {
        text(
            frame,
            (4 * unit, bottom - line * LINE * unit),
            WHITE,
            &content,
        );
    }
}

/// The window owns slow mode, so it adds this to the received frame.
pub fn slow_mode(frame: &mut RgbImage) {
    const LABEL: &str = "SLOW MODE";
    let unit = scale(frame);
    let (right, bottom) = size(frame);
    let corner = right - width(LABEL, unit) - 4 * unit;
    text(frame, (corner, bottom - LINE * unit), RED, LABEL);
}

/// Percentage of pixels in each of eight brightness ranges, darkest first.
fn histogram(frame: &RgbImage) -> [i32; 8] {
    let mut counts = [0_u64; 8];
    for pixel in frame.pixels() {
        counts[usize::from(pixel.to_luma()[0] / 32)] += 1;
    }
    let total = counts.iter().sum::<u64>().max(1);
    counts.map(|count| i32::try_from(count * 100 / total).unwrap_or(0))
}

#[expect(
    clippy::cast_possible_truncation,
    clippy::cast_precision_loss,
    reason = "detector and preview limits keep pixel coordinates within i32 and f32"
)]
fn pixel(frame: &RgbImage, x: f32, y: f32) -> (i32, i32) {
    (
        (x * frame.width() as f32) as i32,
        (y * frame.height() as f32) as i32,
    )
}

fn outline(frame: &mut RgbImage, face: Outline, color: Rgb<u8>) {
    let [left, top, right, bottom] = face.bounds;
    let ((left, top), (right, bottom)) = (pixel(frame, left, top), pixel(frame, right, bottom));
    for inset in 0..2 {
        let size = |from: i32, to: i32| u32::try_from(to - from - 2 * inset).unwrap_or(0).max(1);
        let rect =
            Rect::at(left + inset, top + inset).of_size(size(left, right), size(top, bottom));
        draw_hollow_rect_mut(frame, rect, color);
    }
    let in_frame = 0.0..=1.0;
    for (x, y) in face.landmarks {
        // Landmarks of a cut-off face can lie arbitrarily far outside.
        if !in_frame.contains(&x) || !in_frame.contains(&y) {
            continue;
        }
        let center = pixel(frame, x, y);
        draw_filled_circle_mut(frame, center, 2, YELLOW);
    }
}

/// Put the match above the box and the detector's confidence below it, kept inside the frame.
fn caption(frame: &mut RgbImage, face: Outline, color: Rgb<u8>, content: &str) {
    let unit = scale(frame);
    let (width_limit, height_limit) = size(frame);
    let [left, top, _, bottom] = face.bounds;
    let ((x, top), (_, bottom)) = (pixel(frame, left, top), pixel(frame, left, bottom));
    let place = |content: &str| x.min(width_limit - width(content, unit)).max(0);
    let above = (place(content), (top - LINE * unit).max(0));
    text(frame, above, color, content);
    let confidence = format!("{:.2}", face.confidence);
    let below = (
        place(&confidence),
        (bottom + 2 * unit).min(height_limit - LINE * unit),
    );
    text(frame, below, color, &confidence);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::diagnostics::Face;

    fn face(bounds: [f32; 4], matched: bool, caption: &str) -> Report {
        Report {
            text: "report".into(),
            dark: false,
            faces: vec![Face {
                outline: Outline {
                    bounds,
                    landmarks: [(0.4, 0.4), (0.6, 0.4), (0.5, 0.5), (0.4, 0.6), (0.6, 0.6)],
                    confidence: 0.93,
                },
                matched,
                caption: caption.into(),
            }],
        }
    }

    fn count(frame: &RgbImage, color: Rgb<u8>, xs: std::ops::Range<u32>, y: u32) -> usize {
        xs.flat_map(|x| (y..y + 8).map(move |y| (x, y)))
            .filter(|&(x, y)| *frame.get_pixel(x, y) == color)
            .count()
    }

    #[test]
    fn faces_show_the_match_color_landmarks_and_caption() {
        for (matched, color) in [(true, GREEN), (false, RED)] {
            let mut frame = RgbImage::new(640, 360);
            let report = face([0.25, 0.25, 0.75, 0.75], matched, "desk (0.812 >= 0.65)");
            draw(&mut frame, &report, &Stats::default());
            for (x, y) in [(160, 90), (479, 269), (160, 180), (320, 90), (161, 91)] {
                assert_eq!(*frame.get_pixel(x, y), color, "{x},{y}");
            }
            for (x, y) in [(256, 144), (384, 144), (320, 180), (256, 216), (384, 216)] {
                assert_eq!(*frame.get_pixel(x, y), YELLOW, "{x},{y}");
            }
            // Above the box: the caption. Below it: the confidence.
            assert!(count(&frame, color, 160..320, 80) > 100);
            assert!(count(&frame, color, 160..192, 272) > 20);
        }
    }

    #[test]
    fn every_face_is_boxed_in_its_own_color() {
        let mut frame = RgbImage::new(640, 360);
        let mut report = face([0.05, 0.25, 0.4, 0.75], false, "no match");
        report
            .faces
            .extend(face([0.6, 0.25, 0.95, 0.75], true, "desk").faces);
        // The detector may place a cut-off face's landmarks far away.
        report.faces[0].outline.landmarks[0] = (f32::MAX, f32::INFINITY);
        draw(&mut frame, &report, &Stats::default());
        assert_eq!(*frame.get_pixel(32, 180), RED);
        assert_eq!(*frame.get_pixel(384, 180), GREEN);
    }

    #[test]
    fn state_statistics_and_slow_mode_are_on_the_image() {
        for (dark, color) in [(false, GREEN), (true, RED)] {
            let mut frame = RgbImage::new(640, 360);
            let report = Report {
                dark,
                ..Report::from("No face detected.")
            };
            draw(&mut frame, &report, &Stats::default());
            assert!(count(&frame, color, 556..636, 4) > 50);
            for line in 1..=5 {
                assert!(count(&frame, WHITE, 0..200, 360 - 10 * line) > 30);
            }
            assert!(count(&frame, RED, 0..200, 300) > 50);
            assert_eq!(count(&frame, RED, 560..640, 350), 0);
            slow_mode(&mut frame);
            assert!(count(&frame, RED, 560..640, 350) > 50);
        }
    }

    #[test]
    fn tiny_cut_off_and_foreign_content_is_clipped() {
        for (width, height) in [(1, 1), (30, 700), (1280, 720)] {
            for bounds in [[-0.5, -0.5, 1.5, 1.5], [0.99, 0.99, 1.0, 1.0]] {
                let mut frame = RgbImage::new(width, height);
                draw(
                    &mut frame,
                    &face(bounds, true, "ใบหน้า é"),
                    &Stats::default(),
                );
                slow_mode(&mut frame);
            }
        }
    }

    #[test]
    fn brightness_and_rate_are_measured() {
        let mut frame = RgbImage::new(4, 1);
        frame.put_pixel(0, 0, WHITE);
        assert_eq!(histogram(&frame), [75, 0, 0, 0, 0, 0, 0, 25]);

        let start = Instant::now();
        let mut stats = Stats::default();
        for tick in 0..=10 {
            assert_eq!(stats.fps, 0);
            stats.count(start + Duration::from_millis(100 * tick));
        }
        assert_eq!((stats.fps, stats.frames), (11, 11));
    }
}
