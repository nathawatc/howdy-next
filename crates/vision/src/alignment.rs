use image::{Rgb, RgbImage};
use imageproc::geometric_transformations::{Border, Interpolation, Projection, warp_into};

// foamliu/MobileFaceNet a6cc9032, align_faces.py: the 112-square case returns after centering the 96-wide template.
const REFERENCE: [(f32, f32); 5] = [
    (38.2946, 51.6963),
    (73.5318, 51.5014),
    (56.0252, 71.7366),
    (41.5493, 92.3655),
    (70.7299, 92.2041),
];

fn centroid(points: &[(f32, f32); 5]) -> (f32, f32) {
    let (x, y) = points
        .iter()
        .fold((0.0, 0.0), |(sx, sy), (x, y)| (sx + x, sy + y));
    (x / 5.0, y / 5.0)
}

/// `landmarks` must lie inside `image`; `Candidate::in_view` checks that.
pub fn align(image: &RgbImage, landmarks: [(f32, f32); 5]) -> Option<RgbImage> {
    let (cx, cy) = centroid(&landmarks);
    let (cu, cv) = centroid(&REFERENCE);
    // Least-squares complex scale and translation cannot reflect a face.
    let (mut norm, mut dot, mut cross) = (0.0, 0.0, 0.0);
    for ((x, y), (u, v)) in landmarks.into_iter().zip(REFERENCE) {
        let (x, y) = (x - cx, y - cy);
        let (u, v) = (u - cu, v - cv);
        norm += y.mul_add(y, x * x);
        dot += y.mul_add(v, x * u);
        cross += y.mul_add(-u, x * v);
    }
    let (real, imag) = (dot / norm, cross / norm);
    let matrix = [
        real,
        -imag,
        imag.mul_add(cy, real.mul_add(-cx, cu)),
        imag,
        real,
        real.mul_add(-cy, imag.mul_add(-cx, cv)),
        0.0,
        0.0,
        1.0,
    ];
    let projection = Projection::from_matrix(matrix)?;
    // Keep each projected point inside its own non-overlapping reference neighborhood.
    // Coincident landmarks have no scale and project to non-finite points.
    for (i, point) in landmarks.into_iter().enumerate() {
        let (x, y) = projection * point;
        let (u, v) = REFERENCE[i];
        let diameter = 2.0 * (x - u).hypot(y - v);
        if !diameter.is_finite()
            || REFERENCE
                .iter()
                .enumerate()
                .any(|(j, &(p, q))| i != j && diameter >= (p - u).hypot(q - v))
        {
            return None;
        }
    }
    let mut aligned = RgbImage::new(112, 112);
    warp_into(
        image,
        projection,
        Interpolation::Bilinear,
        Border::Constant(Rgb([0; 3])),
        &mut aligned,
    );
    Some(aligned)
}

#[test]
fn undoes_rotation_scale_and_translation() {
    let mut image = RgbImage::new(256, 256);
    image.put_pixel(150, 86, Rgb([255, 0, 0]));
    let points = REFERENCE.map(|(x, y)| (y.mul_add(-2.0, 252.0), x.mul_add(2.0, 10.0)));
    let aligned = align(&image, points).unwrap();
    assert_eq!(aligned.dimensions(), (112, 112));
    assert!(aligned.get_pixel(38, 51)[0] >= 253);
}

#[test]
fn rejects_invalid_landmarks() {
    let line = [
        (20.0, 40.0),
        (40.0, 40.0),
        (30.0, 40.0),
        (22.0, 40.0),
        (38.0, 40.0),
    ];
    let mut displaced = REFERENCE;
    displaced[2] = (8.0, 8.0);
    for points in [line, displaced] {
        assert!(align(&RgbImage::new(112, 112), points).is_none());
    }
    let image = RgbImage::new(16, 16);
    for x in [f32::NAN, f32::INFINITY, f32::MAX, -1.0, 16.0, 4.0] {
        let mut points = [(4.0, 4.0); 5];
        points[0].0 = x;
        assert!(align(&image, points).is_none());
    }
}
