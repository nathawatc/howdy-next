//! Pipeline-specific templates, independent of inference and storage dependencies.
#![forbid(unsafe_code)]

use std::fmt;

/// Change this when weights, preprocessing or embedding semantics become incompatible.
pub const PIPELINE_ID: &str = "yunet-2026may/mobilefacenet-b7120c09/rgb320-flip-cosine-v1";

/// Length of the recognizer's output vector.
pub const DIMENSIONS: usize = 128;

#[derive(Clone)]
pub struct Embedding([f32; DIMENSIONS]);

impl fmt::Debug for Embedding {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Embedding").finish_non_exhaustive()
    }
}

const MIN_SQUARED_NORM: f64 = 1e-12;
const UNIT_NORM_TOLERANCE: f64 = 1e-5;

fn squared_norm(values: &[f32; DIMENSIONS]) -> f64 {
    values.iter().map(|&x| f64::from(x) * f64::from(x)).sum()
}

impl Embedding {
    /// Reject zero, non-finite and numerically degenerate model outputs.
    #[must_use]
    pub fn normalize(values: [f32; DIMENSIONS]) -> Option<Self> {
        let sq = squared_norm(&values);
        if !(MIN_SQUARED_NORM..=f64::from(f32::MAX)).contains(&sq) {
            return None;
        }
        let norm = sq.sqrt();
        #[expect(
            clippy::cast_possible_truncation,
            reason = "normalized components are bounded by 1.0 and fit in f32"
        )]
        let normalized = values.map(|x| (f64::from(x) / norm) as f32);
        Self::from_normalized(normalized)
    }

    /// Check stored vectors without silently repairing damaged templates.
    #[must_use]
    pub fn from_normalized(values: [f32; DIMENSIONS]) -> Option<Self> {
        ((squared_norm(&values) - 1.0).abs() <= UNIT_NORM_TOLERANCE).then_some(Self(values))
    }

    #[must_use]
    pub const fn components(&self) -> &[f32; DIMENSIONS] {
        &self.0
    }

    #[must_use]
    pub fn cosine(&self, other: &Self) -> f32 {
        self.0
            .iter()
            .zip(&other.0)
            .map(|(x, y)| x * y)
            .sum::<f32>()
            .clamp(-1.0, 1.0)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rejects_invalid_vectors_before_scoring() {
        for value in [
            0.0,
            -0.0,
            f32::NAN,
            f32::INFINITY,
            f32::NEG_INFINITY,
            f32::MAX,
            f32::MIN_POSITIVE,
            f32::from_bits(1),
        ] {
            assert!(Embedding::normalize([value; 128]).is_none(), "{value:?}");
            assert!(
                Embedding::from_normalized([value; 128]).is_none(),
                "{value:?}"
            );
        }
        // Single bad element mixed into an otherwise unit-length vector must fail.
        for bad in [f32::NAN, f32::INFINITY, f32::NEG_INFINITY, f32::MAX] {
            let mut mixed = [0.0; 128];
            mixed[0] = 1.0;
            mixed[127] = bad;
            assert!(Embedding::normalize(mixed).is_none());
            assert!(Embedding::from_normalized(mixed).is_none());
        }
        // Overflowing sum of finite squares must fail.
        let mut big = [0.0; 128];
        big[0] = 1e20;
        big[1] = 1e20;
        assert!(Embedding::normalize(big).is_none());
        assert!(Embedding::from_normalized(big).is_none());
        assert!(Embedding::from_normalized([1.0; 128]).is_none());
    }

    #[test]
    fn enforces_near_zero_floor_and_avoids_f32_summation_drift() {
        // Near-zero vectors below MIN_SQUARED_NORM and subnormal-squaring noise are rejected.
        for tiny in [2.0_f32.powi(-64), 1e-10, 1e-7, 9.99e-7] {
            let mut v = [0.0; 128];
            v[1] = tiny;
            assert!(Embedding::normalize(v).is_none(), "accepted {tiny:e}");
        }
        for uniform_tiny in [1e-20_f32, 1e-8] {
            assert!(
                Embedding::normalize([uniform_tiny; 128]).is_none(),
                "accepted uniform {uniform_tiny:e}"
            );
        }
        // Small valid vectors above the floor normalize cleanly.
        for small in [2e-6_f32, -2e-6] {
            let mut v = [0.0; 128];
            v[0] = small;
            let emb = Embedding::normalize(v).unwrap();
            assert!((emb.cosine(&emb) - 1.0).abs() < 1e-5);
        }
        let small_uniform = Embedding::normalize([1e-6_f32; 128]).unwrap();
        assert!((small_uniform.cosine(&small_uniform) - 1.0).abs() < 1e-5);

        // Well-conditioned O(1) vector that fails naive f32 left-to-right summation at 1e-5.
        let mut drift = [0.003_068_761_2_f32; 128];
        drift[0] = 1.414_213_7_f32;
        drift[127] = 0.107_194_54_f32;
        let normalized = Embedding::normalize(drift).unwrap();
        assert!((normalized.cosine(&normalized) - 1.0).abs() < 1e-5);
    }

    #[test]
    fn from_normalized_boundaries_cosine_properties_and_redacted_debug() {
        // Positive and boundary checks on from_normalized (including subnormal residual component).
        let mut unit = [0.0; 128];
        unit[0] = 1.0;
        assert!(Embedding::from_normalized(unit).is_some());
        unit[1] = f32::from_bits(1);
        assert!(Embedding::from_normalized(unit).is_some());

        let mut inside = [0.0; 128];
        inside[0] = 1.000_004;
        let pos = Embedding::from_normalized(inside).unwrap();
        inside[0] = -1.000_004;
        let neg = Embedding::from_normalized(inside).unwrap();
        // Tolerance-edge vectors clamp cleanly to [-1.0, 1.0].
        assert_eq!(pos.cosine(&pos).to_bits(), 1.0_f32.to_bits());
        assert_eq!(pos.cosine(&neg).to_bits(), (-1.0_f32).to_bits());

        for outside in [1.000_01_f32, 0.999_99] {
            let mut v = [0.0; 128];
            v[0] = outside;
            assert!(Embedding::from_normalized(v).is_none(), "{outside}");
        }

        // Components preserve exact normalized values; orthogonal cosine is +0.0 and symmetric.
        let mut axis0 = [0.0; 128];
        axis0[0] = 3.0;
        axis0[1] = 4.0;
        let scaled = Embedding::normalize(axis0).unwrap();
        assert!((scaled.components()[0] - 0.6).abs() < 1e-6);
        assert!((scaled.components()[1] - 0.8).abs() < 1e-6);
        assert!(scaled.components()[2..].iter().all(|&c| c == 0.0));

        let mut basis_x = [0.0; 128];
        basis_x[0] = 1.0;
        let mut basis_y = [0.0; 128];
        basis_y[1] = 1.0;
        let ex = Embedding::from_normalized(basis_x).unwrap();
        let ey = Embedding::from_normalized(basis_y).unwrap();
        assert_eq!(ex.cosine(&ey).to_bits(), 0.0_f32.to_bits());
        assert_eq!(scaled.cosine(&ex).to_bits(), ex.cosine(&scaled).to_bits());

        let positive = Embedding::normalize([2.0; 128]).unwrap();
        let negative = Embedding::normalize([-1.0; 128]).unwrap();
        assert!((positive.cosine(&positive) - 1.0).abs() < 1e-5);
        assert!((positive.cosine(&negative) + 1.0).abs() < 1e-5);
        assert_eq!(format!("{positive:?}"), "Embedding { .. }");
        assert_eq!(format!("{positive:#?}"), "Embedding { .. }");
    }
}
