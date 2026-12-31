//! The pinned models. A login checks their owner, mode and size. `cargo xtask dist` checks the digests,
//! because hashing at every login would only slow it down.

use howdy_next_files::ModelDirectory;
use std::io;

pub const YUNET: (&str, usize) = ("face_detection_yunet_2026may.onnx", 229_738);
pub const MOBILEFACENET: (&str, usize) = ("MobileFaceNet.onnx", 3_998_070);

pub fn installed() -> io::Result<(Vec<u8>, Vec<u8>)> {
    let dir = ModelDirectory::open()?;
    Ok((dir.read(YUNET)?, dir.read(MOBILEFACENET)?))
}
