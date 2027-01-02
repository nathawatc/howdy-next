use std::{fs, path::Path};

/// Replacing the detector without a new ID would compare old enrollments against the new one. The
/// reference values in `pinned.rs` notice a new recognizer.
#[test]
fn the_pipeline_id_names_the_pinned_detector() {
    let release = crate::assets::YUNET
        .0
        .strip_prefix("face_detection_yunet_")
        .and_then(|name| name.strip_suffix(".onnx"))
        .unwrap();
    let id = howdy_next_template::PIPELINE_ID;
    assert!(id.starts_with(&format!("yunet-{release}/")), "{id}");
}

pub fn pipeline() -> crate::Pipeline {
    let detector = load(crate::assets::YUNET);
    let recognizer = load(crate::assets::MOBILEFACENET);
    crate::Pipeline::load(detector, recognizer).expect("load pinned models")
}

fn load((name, size): (&str, usize)) -> Vec<u8> {
    let path = Path::new(env!("HOWDY_NEXT_TEST_MODELS")).join(name);
    let model = fs::read(&path).unwrap_or_else(|error| {
        panic!(
            "{}: {error}; run cargo xtask dist or set HOWDY_NEXT_MODEL_DIR",
            path.display()
        )
    });
    // A login refuses a model of any other size.
    assert_eq!(model.len(), size, "{name}");
    model
}
