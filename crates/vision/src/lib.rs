//! CPU face verification features. A similarity score is not an authentication decision.
//!
//! Each face is judged alone: a bystander or an unusable face never hides another one. Finding no face
//! is a normal result, and failed inference is an error.
#![forbid(unsafe_code)]

mod alignment;
mod assets;
mod detect;
#[cfg(test)]
mod fixtures;
#[cfg(test)]
mod pinned;
#[cfg(test)]
mod synthetic;

use howdy_next_config::DarkThreshold;
use howdy_next_template::DIMENSIONS;
pub use howdy_next_template::Embedding;
use image::{Pixel, RgbImage};
use rten::{
    DataType,
    Dimension::{Fixed, Symbolic},
    Model, ValueType,
};
use rten_tensor::{NdTensor, prelude::*};

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("cannot read installed face models: {0}")]
    Assets(#[from] std::io::Error),
    #[error("cannot load face model: {0}")]
    Load(#[from] rten::LoadError),
    #[error("inference failed: {0}")]
    Inference(#[from] rten::RunError),
    #[error("cannot resize frame: {0}")]
    Resize(#[from] fast_image_resize::ResizeError),
    #[error("multiple faces detected")]
    MultipleFaces,
    #[error("detected face is partly out of view or at an unusable angle")]
    UnusableFace,
    #[error("detected face is too dark")]
    TooDark,
    #[error("{0}")]
    Invalid(&'static str),
}

/// From darkest to brightest.
#[derive(Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Brightness {
    Black,
    Dark,
    Lit,
}

impl Brightness {
    /// Count pixels in the darkest eighth of the luminance range.
    #[must_use]
    #[expect(
        clippy::cast_precision_loss,
        reason = "camera frames and aligned crops have far fewer than 2^53 pixels"
    )]
    pub fn measure(image: &RgbImage, threshold: DarkThreshold) -> Self {
        let total = image.pixels().len();
        let dark = image.pixels().filter(|p| p.to_luma()[0] < 32).count();
        if dark == total {
            Self::Black
        } else if 100.0 * dark as f64 / total as f64 > threshold.percent() {
            Self::Dark
        } else {
            Self::Lit
        }
    }
}

/// Where one face was found, as fractions of the frame's width and height.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Outline {
    /// Left, top, right and bottom. A face at the edge can extend past `0.0..=1.0`.
    pub bounds: [f32; 4],
    /// Both eyes, the nose and both mouth corners.
    pub landmarks: [(f32, f32); 5],
    /// The detector's confidence that this is a face, not a match score.
    pub confidence: f32,
}

/// A detected face and its template, or why it cannot be compared.
pub type Located = (Outline, Result<Embedding, Error>);

/// Trusted model bytes staged before the worker loses filesystem access.
#[derive(Debug)]
pub struct Assets(Vec<u8>, Vec<u8>);

impl Assets {
    /// # Errors
    /// Rejects missing, untrusted or incorrectly sized package assets.
    pub fn installed() -> Result<Self, Error> {
        let (detector, recognizer) = assets::installed()?;
        Ok(Self(detector, recognizer))
    }

    /// # Errors
    /// Rejects malformed or incompatible models. May start inference threads.
    pub fn into_pipeline(self) -> Result<Pipeline, Error> {
        Pipeline::load(self.0, self.1)
    }
}

#[derive(Debug)]
pub struct Pipeline {
    detector: Model,
    recognizer: Model,
}

impl Pipeline {
    /// Load the package-managed `YuNet` and `MobileFaceNet` models once per session.
    ///
    /// # Errors
    /// Rejects missing, untrusted, incorrectly sized or incompatible assets.
    pub fn installed() -> Result<Self, Error> {
        Assets::installed()?.into_pipeline()
    }

    fn load(detector: Vec<u8>, recognizer: Vec<u8>) -> Result<Self, Error> {
        let detector = Model::load(detector)?;
        let recognizer = Model::load(recognizer)?;
        let invalid = || Error::Invalid("unexpected face model inputs or outputs");
        let ([input], [rgb], [embedding]) = (
            detector.input_ids(),
            recognizer.input_ids(),
            recognizer.output_ids(),
        ) else {
            return Err(invalid());
        };
        check_node(&detector, *input, "input", &[Some(1), Some(3), None, None])?;
        check_node(
            &recognizer,
            *rgb,
            "input0",
            &[Some(1), Some(3), Some(112), Some(112)],
        )?;
        check_node(
            &recognizer,
            *embedding,
            "output0",
            &[Some(1), Some(DIMENSIONS)],
        )?;
        let mut outputs = detector.output_ids().iter();
        for (name, channels) in [("cls", 1), ("obj", 1), ("bbox", 4), ("kps", 10)] {
            for stride in detect::STRIDES {
                check_node(
                    &detector,
                    *outputs.next().ok_or_else(invalid)?,
                    &format!("{name}_{stride}"),
                    &[Some(1), None, Some(channels)],
                )?;
            }
        }
        if outputs.next().is_some() {
            return Err(invalid());
        }
        Ok(Self {
            detector,
            recognizer,
        })
    }

    /// Extract the template of the only face, for enrollment.
    /// Returns `Ok(None)` only when the detector found no face.
    ///
    /// # Errors
    /// Rejects several faces, a too-dark or unusably placed face, invalid frames and inference
    /// failures.
    pub fn extract(
        &self,
        frame: RgbImage,
        dark_threshold: DarkThreshold,
    ) -> Result<Option<Embedding>, Error> {
        let mut faces = self.faces(frame, dark_threshold)?;
        if faces.len() > 1 {
            return Err(Error::MultipleFaces);
        }
        faces.next().map(|(_, embedding)| embedding).transpose()
    }

    /// Locate every face, most confident first. Each template is computed only when the
    /// iterator reaches it, so a caller can stop at a match or a deadline.
    ///
    /// # Errors
    /// Rejects invalid frames and detection failures.
    pub fn faces(
        &self,
        frame: RgbImage,
        dark_threshold: DarkThreshold,
    ) -> Result<impl ExactSizeIterator<Item = Located>, Error> {
        let frame = detect::working_frame(frame)?;
        let faces = detect::detect(&self.detector, &frame)?;
        Ok(faces
            .into_iter()
            .map(move |face| self.locate(&frame, &face, dark_threshold)))
    }

    fn locate(
        &self,
        frame: &RgbImage,
        face: &detect::Candidate,
        dark_threshold: DarkThreshold,
    ) -> Located {
        #[expect(
            clippy::cast_precision_loss,
            reason = "detection bounds both dimensions far below 2^24"
        )]
        let (width, height) = (frame.width() as f32, frame.height() as f32);
        let ([left, top, right, bottom], points) = (face.bounds, face.landmarks);
        let outline = Outline {
            bounds: [left / width, top / height, right / width, bottom / height],
            landmarks: points.map(|(x, y)| (x / width, y / height)),
            confidence: face.score,
        };
        let embedding = face
            .in_view((width, height))
            .then(|| alignment::align(frame, points))
            .flatten()
            .ok_or(Error::UnusableFace)
            .and_then(|face| self.embed(&face, dark_threshold));
        (outline, embedding)
    }

    fn embed(&self, face: &RgbImage, dark_threshold: DarkThreshold) -> Result<Embedding, Error> {
        // IR illuminates the face, not necessarily the background.
        if Brightness::measure(face, dark_threshold) != Brightness::Lit {
            return Err(Error::TooDark);
        }
        let mut sum = [0.0; DIMENSIONS];
        // foamliu/MobileFaceNet a6cc9032 data_gen.py and lfw_eval.py: RGB and its mirror.
        for flip in [false, true] {
            let mut input = NdTensor::<f32, 4>::zeros([1, 3, 112, 112]);
            for (x, y, pixel) in face.enumerate_pixels() {
                let x = if flip { 111 - x } else { x };
                for (c, (mean, std)) in [(0.485, 0.229), (0.456, 0.224), (0.406, 0.225)]
                    .into_iter()
                    .enumerate()
                {
                    input[[0, c, y as usize, x as usize]] =
                        (f32::from(pixel[c]) / 255.0 - mean) / std;
                }
            }
            let output = self.recognizer.run_one(input.into(), None)?;
            accumulate(&mut sum, &output)?;
        }
        Embedding::normalize(sum).ok_or(Error::Invalid("invalid face embedding"))
    }
}

fn check_node(
    model: &Model,
    id: rten::NodeId,
    name: &str,
    shape: &[Option<usize>],
) -> Result<(), Error> {
    if model.node_info(id).is_some_and(|node| {
        node.name() == Some(name)
            && node.dtype() == Some(ValueType::Tensor(DataType::Float))
            // RTen rewrites symbolic names to expressions during shape inference.
            && node.shape().is_some_and(|actual| actual.into_iter().map(|d| match d {
                Fixed(n) => Some(n), Symbolic(_) => None,
            }).eq(shape.iter().copied()))
    }) {
        Ok(())
    } else {
        Err(Error::Invalid("incompatible face model interface"))
    }
}

fn accumulate(sum: &mut [f32; DIMENSIONS], output: &rten::Value) -> Result<(), Error> {
    let vector = validated_output(output, &[1, DIMENSIONS])?;
    let squared_norm = vector.iter().map(|x| x * x).sum::<f32>();
    if !squared_norm.is_normal() {
        return Err(Error::Invalid("degenerate MobileFaceNet output"));
    }
    for (value, component) in sum.iter_mut().zip(vector.iter()) {
        *value += component;
    }
    Ok(())
}

fn validated_output<'a>(
    output: &'a rten::Value,
    shape: &[usize],
) -> Result<rten_tensor::TensorView<'a, f32>, Error> {
    output
        .as_tensor_view::<f32>()
        .filter(|v| v.shape() == shape && v.iter().all(|x| x.is_finite()))
        .ok_or(Error::Invalid("invalid face model output"))
}

#[test]
fn malformed_model_outputs_are_not_no_face() {
    for mut sum in [[0.; 128], [1.; 128]] {
        let zero = NdTensor::<f32, 2>::zeros([1, 128]).into();
        assert!(accumulate(&mut sum, &zero).is_err());
    }
    let wrong_type = NdTensor::<i32, 2>::zeros([1, 128]).into();
    assert!(validated_output(&wrong_type, &[1, 128]).is_err());
    for shape in [[128, 1], [1, 127], [1, 129]] {
        let output = NdTensor::<f32, 2>::zeros(shape).into();
        assert!(validated_output(&output, &[1, 128]).is_err());
    }
    for invalid in [f32::NAN, f32::INFINITY, f32::NEG_INFINITY] {
        let mut head = NdTensor::<f32, 3>::zeros([1, 2, 10]);
        head[[0, 1, 9]] = invalid;
        assert!(validated_output(&head.into(), &[1, 2, 10]).is_err());
    }
}

#[test]
fn brightness_classifies_black_dark_and_lit_boundaries() {
    let threshold = DarkThreshold::default();
    assert_eq!(
        Brightness::measure(&RgbImage::new(0, 0), threshold),
        Brightness::Black
    );
    assert_eq!(
        Brightness::measure(&RgbImage::from_pixel(4, 1, image::Rgb([31; 3])), threshold),
        Brightness::Black
    );
    let mut mixed = RgbImage::from_pixel(4, 1, image::Rgb([31; 3]));
    mixed.put_pixel(0, 0, image::Rgb([32; 3]));
    assert_eq!(Brightness::measure(&mixed, threshold), Brightness::Lit);
    assert_eq!(
        Brightness::measure(&mixed, DarkThreshold::try_from(74.9).unwrap()),
        Brightness::Dark
    );
}
