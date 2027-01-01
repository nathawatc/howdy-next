//! The enrollment file format, version 1: a Postcard header followed by counted records and
//! fixed-size f32 templates.
//!
//! A valid empty list means "no enrollments". A zero-byte file is damaged.
#![forbid(unsafe_code)]

use howdy_next_template::{DIMENSIONS, Embedding, PIPELINE_ID};
use serde::{Deserialize, Serialize};
use std::collections::BTreeSet;

#[cfg(test)]
mod tests;

pub const MAX_BYTES: usize = 1024 * 1024;
const MAX_ENTRIES: usize = 256;
pub const MAX_LABEL_BYTES: usize = 24;
const MAX_EMBEDDINGS: usize = 32;
const VERSION: u8 = 1;

#[derive(Serialize, Deserialize)]
struct Header<'a> {
    version: u8,
    pipeline: &'a str,
    entries: u16,
}

#[derive(Serialize, Deserialize)]
struct Record<'a> {
    id: u32,
    label: &'a str,
    unix_seconds: u64,
    embeddings: u8,
}

#[derive(Debug, thiserror::Error, PartialEq, Eq)]
pub enum Error {
    #[error("malformed enrollment data")]
    Invalid,
    #[error(
        "unsupported enrollment version or inference pipeline; run howdy-next clear, then howdy-next add"
    )]
    Incompatible,
    #[error("enrollment limit exceeded")]
    Oversized,
    #[error("duplicate enrollment ID")]
    DuplicateId,
    #[error(
        "expected a nonblank label of at most {} bytes without controls or path separators",
        MAX_LABEL_BYTES
    )]
    InvalidLabel,
}

#[derive(Debug, Clone)]
pub struct Entry {
    id: u32,
    label: String,
    unix_seconds: u64,
    embeddings: Vec<Embedding>,
}

impl Entry {
    /// # Errors
    /// Rejects invalid metadata or an empty or excessive template list.
    pub fn new(
        id: u32,
        label: String,
        unix_seconds: u64,
        embeddings: Vec<Embedding>,
    ) -> Result<Self, Error> {
        validate_record(&label, unix_seconds, embeddings.len())?;
        Ok(Self {
            id,
            label,
            unix_seconds,
            embeddings,
        })
    }

    #[must_use]
    pub const fn id(&self) -> u32 {
        self.id
    }

    #[must_use]
    pub fn label(&self) -> &str {
        &self.label
    }

    #[must_use]
    pub const fn unix_seconds(&self) -> u64 {
        self.unix_seconds
    }

    #[must_use]
    pub fn embeddings(&self) -> &[Embedding] {
        &self.embeddings
    }
}

/// The highest score and its enrollment, shared by diagnostics and authentication.
/// `None` without templates.
#[must_use]
pub fn best_match<'a>(embedding: &Embedding, enrollment: &'a [Entry]) -> Option<(f32, &'a Entry)> {
    enrollment
        .iter()
        .flat_map(|entry| {
            let score = move |reference| (embedding.cosine(reference), entry);
            entry.embeddings().iter().map(score)
        })
        .max_by(|(left, _), (right, _)| left.total_cmp(right))
}

/// # Errors
/// Rejects unsafe, blank or oversized labels before capture and during decoding.
pub fn validate_label(label: &str) -> Result<(), Error> {
    if label.len() > MAX_LABEL_BYTES
        || label.trim().is_empty()
        || label.contains(['/', '\\'])
        || label.chars().any(char::is_control)
    {
        return Err(Error::InvalidLabel);
    }
    Ok(())
}

fn validate_record(label: &str, unix_seconds: u64, count: usize) -> Result<(), Error> {
    validate_label(label)?;
    if count == 0 || i64::try_from(unix_seconds).is_err() {
        return Err(Error::Invalid);
    }
    if count > MAX_EMBEDDINGS {
        return Err(Error::Oversized);
    }
    Ok(())
}

/// # Errors
/// Rejects repeated IDs or a collection exceeding the entry or byte budget.
pub fn encode(entries: &[Entry]) -> Result<Vec<u8>, Error> {
    if entries.len() > MAX_ENTRIES {
        return Err(Error::Oversized);
    }
    let header = Header {
        version: VERSION,
        pipeline: PIPELINE_ID,
        entries: u16::try_from(entries.len()).map_err(|_| Error::Oversized)?,
    };
    let mut bytes = postcard::to_extend(&header, Vec::new()).map_err(|_| Error::Invalid)?;
    let mut ids = BTreeSet::new();
    for entry in entries {
        if !ids.insert(entry.id) {
            return Err(Error::DuplicateId);
        }
        let record = Record {
            id: entry.id,
            label: &entry.label,
            unix_seconds: entry.unix_seconds,
            embeddings: u8::try_from(entry.embeddings.len()).map_err(|_| Error::Oversized)?,
        };
        bytes = postcard::to_extend(&record, bytes).map_err(|_| Error::Invalid)?;
        if bytes.len() + entry.embeddings.len() * size_of::<[f32; DIMENSIONS]>() > MAX_BYTES {
            return Err(Error::Oversized);
        }
        for vector in &entry.embeddings {
            bytes.extend(vector.components().iter().flat_map(|x| x.to_le_bytes()));
        }
    }
    Ok(bytes)
}

// Postcard accepts redundant varint bytes. Check the small, borrowed metadata
// against its canonical encoding; fixed-width template components need no such pass.
fn metadata<'a, T: Deserialize<'a> + Serialize>(bytes: &mut &'a [u8]) -> Result<T, Error> {
    let (value, rest) = postcard::take_from_bytes::<T>(bytes).map_err(|_| Error::Invalid)?;
    let canonical = postcard::to_extend(&value, Vec::new()).map_err(|_| Error::Invalid)?;
    if bytes[..bytes.len() - rest.len()] != canonical {
        return Err(Error::Invalid);
    }
    *bytes = rest;
    Ok(value)
}

/// Decode exactly one file. No wire length controls allocation before validation.
///
/// # Errors
/// Rejects malformed, incompatible, oversized or ambiguous enrollment data.
pub fn decode(mut bytes: &[u8]) -> Result<Vec<Entry>, Error> {
    if bytes.len() > MAX_BYTES {
        return Err(Error::Oversized);
    }
    let header: Header = metadata(&mut bytes)?;
    if header.version != VERSION || header.pipeline != PIPELINE_ID {
        return Err(Error::Incompatible);
    }
    let count = usize::from(header.entries);
    if count > MAX_ENTRIES {
        return Err(Error::Oversized);
    }
    let mut entries = Vec::with_capacity(count);
    let mut ids = BTreeSet::new();
    for _ in 0..count {
        let record: Record = metadata(&mut bytes)?;
        let n = usize::from(record.embeddings);
        validate_record(record.label, record.unix_seconds, n)?;
        if !ids.insert(record.id) {
            return Err(Error::DuplicateId);
        }
        let mut embeddings = Vec::with_capacity(n);
        for _ in 0..n {
            let (vector, rest) = bytes
                .split_first_chunk::<{ size_of::<[f32; DIMENSIONS]>() }>()
                .ok_or(Error::Invalid)?;
            let (components, _) = vector.as_chunks();
            let vector = std::array::from_fn(|i| f32::from_le_bytes(components[i]));
            embeddings.push(Embedding::from_normalized(vector).ok_or(Error::Invalid)?);
            bytes = rest;
        }
        entries.push(Entry {
            id: record.id,
            label: record.label.to_owned(),
            unix_seconds: record.unix_seconds,
            embeddings,
        });
    }
    if !bytes.is_empty() {
        return Err(Error::Invalid);
    }
    Ok(entries)
}
