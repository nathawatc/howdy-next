//! A drawn face that `YuNet` detects. The sandbox check in crates/compare includes this file.

use image::RgbImage;

pub fn face() -> RgbImage {
    RgbImage::from_fn(320, 320, |x, y| {
        let (xf, yf) = (
            f32::from(u16::try_from(x).unwrap()),
            f32::from(u16::try_from(y).unwrap()),
        );
        let dx = (xf - 160.0) / 56.0;
        let dy = (yf - 160.0) / 72.0;
        let r2 = dy.mul_add(dy, dx * dx);
        if r2 > 1.0 {
            return image::Rgb([40, 40, 40]);
        }
        let shade = 0.35_f32.mul_add(-r2, 1.0).clamp(0.0, 1.0);
        #[expect(
            clippy::cast_possible_truncation,
            clippy::cast_sign_loss,
            reason = "shade is clamped to 0.0..=1.0 so 210.0 * shade is in 0..=210"
        )]
        let mut luma = (210.0 * shade) as u8;
        let in_ellipse = |cx: f32, cy: f32, rx: f32, ry: f32| {
            let ex = (xf - cx) / rx;
            let ey = (yf - cy) / ry;
            ey.mul_add(ey, ex * ex) <= 1.0
        };
        if in_ellipse(138.0, 144.0, 10.0, 6.0) || in_ellipse(182.0, 144.0, 10.0, 6.0) {
            luma = 35;
        } else if in_ellipse(138.0, 134.0, 14.0, 3.0) || in_ellipse(182.0, 134.0, 14.0, 3.0) {
            luma = 55;
        } else if in_ellipse(160.0, 168.0, 7.0, 10.0) {
            luma = 125;
        } else if in_ellipse(160.0, 194.0, 18.0, 5.0) {
            luma = 60;
        }
        image::Rgb([luma, luma.saturating_sub(15), luma.saturating_sub(25)])
    })
}
