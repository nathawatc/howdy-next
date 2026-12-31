use super::*;

const PIPELINE: &str = "yunet-2026may/mobilefacenet-b7120c09/rgb320-flip-cosine-v1";

fn golden() -> Vec<u8> {
    let mut bytes = vec![1, 58];
    bytes.extend_from_slice(PIPELINE.as_bytes());
    bytes.extend_from_slice(&[1, 7, 1, b'x', 42, 1]);
    bytes.extend_from_slice(&1.0_f32.to_le_bytes());
    bytes.extend_from_slice(&[0; 127 * 4]);
    bytes
}

#[test]
fn decodes_hand_built_golden_and_encodes_same_wire_bytes() {
    let bytes = golden();
    let entries = decode(&bytes).unwrap();
    assert_eq!(entries.len(), 1);
    let entry = &entries[0];
    assert_eq!(
        (entry.id, entry.label.as_str(), entry.unix_seconds),
        (7, "x", 42)
    );
    assert_eq!(entry.embeddings.len(), 1);
    assert_eq!(
        entry.embeddings[0].components()[0].to_bits(),
        1.0_f32.to_bits()
    );
    assert!(
        entry.embeddings[0].components()[1..]
            .iter()
            .all(|&x| x == 0.0)
    );
    assert_eq!(encode(&entries).unwrap(), bytes);
}

#[test]
fn every_entry_keeps_its_own_metadata_and_embeddings() {
    let vector = |axis: usize| {
        let mut vector = [0.0; DIMENSIONS];
        vector[axis] = 1.0;
        Embedding::normalize(vector).unwrap()
    };
    let expected = [
        (3, "desk", 10, vec![0, 1, 2]),
        (9, "glasses", 20, vec![3]),
        (4, "ir", 30, vec![5, 4]),
    ];
    let entries: Vec<_> = expected
        .iter()
        .map(|(id, label, time, axes)| {
            let embeddings = axes.iter().map(|&axis| vector(axis)).collect();
            Entry::new(*id, (*label).to_owned(), *time, embeddings).unwrap()
        })
        .collect();
    let decoded = decode(&encode(&entries).unwrap()).unwrap();
    assert_eq!(decoded.len(), expected.len());
    for (entry, (id, label, time, axes)) in decoded.iter().zip(&expected) {
        assert_eq!(
            (entry.id, entry.label.as_str(), entry.unix_seconds),
            (*id, *label, *time)
        );
        let stored = entry.embeddings.iter().map(|stored| {
            let mut ones = stored.components().iter().enumerate();
            ones.find(|(_, component)| **component > 0.5).unwrap().0
        });
        assert_eq!(&stored.collect::<Vec<_>>(), axes);
    }
}

#[test]
fn rejects_every_truncated_prefix_and_trailing_data() {
    let bytes = golden();
    for end in 0..bytes.len() {
        assert!(
            decode(&bytes[..end]).is_err(),
            "accepted prefix of length {end}"
        );
    }
    let mut trailing = bytes;
    trailing.push(0);
    assert!(decode(&trailing).is_err());
}

#[test]
fn rejects_incompatible_header_and_malformed_pipeline_utf8() {
    for version in [0, 2, 255] {
        let mut bytes = golden();
        bytes[0] = version;
        assert!(matches!(decode(&bytes), Err(Error::Incompatible)));
    }

    let empty_pipeline = postcard::to_extend(
        &Header {
            version: VERSION,
            pipeline: "",
            entries: 0,
        },
        Vec::new(),
    )
    .unwrap();
    assert!(matches!(decode(&empty_pipeline), Err(Error::Incompatible)));

    let mut bytes = golden();
    bytes[2] = b'X';
    assert!(matches!(decode(&bytes), Err(Error::Incompatible)));

    let mut bytes = golden();
    bytes[2] = 0xff;
    assert!(matches!(decode(&bytes), Err(Error::Invalid)));

    let mut bytes = golden();
    bytes[63] = 0xff;
    assert!(matches!(decode(&bytes), Err(Error::Invalid)));

    // Long (>128 byte) canonical pipeline and label fields keep their specific error classes.
    let long_pipeline = "p".repeat(200);
    let long_header = postcard::to_extend(
        &Header {
            version: VERSION,
            pipeline: &long_pipeline,
            entries: 0,
        },
        Vec::new(),
    )
    .unwrap();
    assert!(matches!(decode(&long_header), Err(Error::Incompatible)));

    let long_label = "a".repeat(200);
    let mut long_record = vec![1, 58];
    long_record.extend_from_slice(PIPELINE.as_bytes());
    long_record.push(1);
    long_record = postcard::to_extend(
        &Record {
            id: 7,
            label: &long_label,
            unix_seconds: 42,
            embeddings: 1,
        },
        long_record,
    )
    .unwrap();
    assert!(matches!(decode(&long_record), Err(Error::InvalidLabel)));
}

#[test]
fn rejects_bad_vectors_and_noncanonical_varints() {
    for (bad, invalid_as_tail) in [
        (f32::NAN, true),
        (f32::INFINITY, true),
        (f32::NEG_INFINITY, true),
        (0.0, false),
        (2.0, true),
        (f32::from_bits(1), false),
    ] {
        let mut bytes = golden();
        bytes[66..70].copy_from_slice(&bad.to_le_bytes());
        assert!(matches!(decode(&bytes), Err(Error::Invalid)));
        // Also reject bad values in the final component (index 127).
        if invalid_as_tail {
            let mut last = golden();
            let end = last.len();
            last[end - 4..end].copy_from_slice(&bad.to_le_bytes());
            assert!(matches!(decode(&last), Err(Error::Invalid)));
        }
    }
    let mut all_subnormal = golden();
    for chunk in all_subnormal[66..].as_chunks_mut::<4>().0 {
        *chunk = f32::from_bits(1).to_le_bytes();
    }
    assert!(matches!(decode(&all_subnormal), Err(Error::Invalid)));

    for prefix in [vec![0xff; 10], vec![0xff, 0xff, 0xff, 0xff, 0x0f]] {
        let mut bytes = golden();
        bytes.splice(1..2, prefix);
        assert!(matches!(decode(&bytes), Err(Error::Invalid)));
    }

    // Exercise non-canonical varints on all 5 varint fields:
    // pipeline.len (1), header.entries (60), record.id (61), record.label.len (62), unix_seconds (64).
    for (offset, redundant) in [
        (1, [0xba, 0x00]),
        (60, [0x81, 0x00]),
        (61, [0x87, 0x00]),
        (62, [0x81, 0x00]),
        (64, [0xaa, 0x00]),
    ] {
        let mut bytes = golden();
        bytes.splice(offset..=offset, redundant);
        assert!(
            matches!(decode(&bytes), Err(Error::Invalid)),
            "accepted non-canonical varint at offset {offset}"
        );
    }
}

#[test]
fn distinguishes_empty_bytes_from_valid_zero_count_file() {
    assert!(matches!(decode(&[]), Err(Error::Invalid)));
    let mut empty = vec![1, 58];
    empty.extend_from_slice(PIPELINE.as_bytes());
    empty.push(0);
    assert!(decode(&empty).unwrap().is_empty());
    assert_eq!(encode(&[]).unwrap(), empty);
    let mut trailing = empty;
    trailing.push(0);
    assert!(matches!(decode(&trailing), Err(Error::Invalid)));
}

fn sample(id: u32, count: usize) -> Entry {
    Entry::new(
        id,
        "กล้อง".into(),
        1,
        vec![Embedding::normalize([1.; 128]).unwrap(); count],
    )
    .unwrap()
}

#[test]
fn label_and_metadata_checks_apply_to_input_and_wire_records() {
    let vector = Embedding::normalize([1.; 128]).unwrap();
    for label in [
        "",
        " \t",
        "  ",
        "\u{00a0}",
        "path/name",
        "a\\b",
        "a\0",
        "a\u{1b}",
        "a\u{7f}",
        "a\u{85}",
        "12345678901234567890123é",
    ] {
        assert!(matches!(
            Entry::new(0, label.into(), 0, vec![vector.clone()]),
            Err(Error::InvalidLabel)
        ));
        let mut bytes = golden();
        bytes.splice(
            62..64,
            std::iter::once(u8::try_from(label.len()).unwrap()).chain(label.bytes()),
        );
        assert!(matches!(decode(&bytes), Err(Error::InvalidLabel)));
    }
    for bad_time in [i64::MAX.unsigned_abs() + 1, u64::MAX] {
        assert_eq!(
            Entry::new(0, "a".into(), bad_time, vec![vector.clone()]).unwrap_err(),
            Error::Invalid
        );
        let mut wire = vec![1, 58];
        wire.extend_from_slice(PIPELINE.as_bytes());
        wire.push(1);
        wire = postcard::to_extend(
            &Record {
                id: 0,
                label: "a",
                unix_seconds: bad_time,
                embeddings: 1,
            },
            wire,
        )
        .unwrap();
        // Append valid embedding bytes so bad_time is the sole defect in wire.
        wire.extend_from_slice(&golden()[66..]);
        assert_eq!(decode(&wire).unwrap_err(), Error::Invalid);
    }
    for (count, expected) in [(0, Error::Invalid), (33, Error::Oversized)] {
        assert_eq!(
            Entry::new(0, "a".into(), 0, vec![vector.clone(); count]).unwrap_err(),
            expected
        );
        let mut bytes = golden();
        bytes[65] = u8::try_from(count).unwrap();
        assert_eq!(decode(&bytes).unwrap_err(), expected);
    }
    let mut max_emb_wire = golden();
    max_emb_wire[65] = u8::MAX;
    assert_eq!(decode(&max_emb_wire).unwrap_err(), Error::Oversized);

    let zero_time = Entry::new(0, "zero".into(), 0, vec![vector.clone()]).unwrap();
    assert_eq!(
        decode(&encode(&[zero_time]).unwrap()).unwrap()[0].unix_seconds(),
        0
    );
    let entry = Entry::new(
        u32::MAX,
        "é".repeat(12),
        i64::MAX.unsigned_abs(),
        vec![vector; 32],
    )
    .unwrap();
    let decoded = decode(&encode(&[entry]).unwrap()).unwrap();
    assert_eq!(decoded[0].embeddings().len(), 32);
    assert_eq!(decoded[0].label().len(), 24);
    assert_eq!(decoded[0].id(), u32::MAX);
    assert_eq!(decoded[0].unix_seconds(), i64::MAX.unsigned_abs());
}

#[test]
fn rejects_duplicate_ids_preserves_order_and_enforces_exact_caps() {
    // Adjacent and non-adjacent duplicate IDs fail in both encode and decode.
    assert_eq!(
        encode(&[sample(3, 1), sample(3, 1)]),
        Err(Error::DuplicateId)
    );
    assert_eq!(
        encode(&[sample(3, 1), sample(1, 1), sample(3, 1)]),
        Err(Error::DuplicateId)
    );
    let mut bytes = golden();
    bytes[60] = 2;
    bytes.extend_from_within(61..);
    assert_eq!(decode(&bytes).unwrap_err(), Error::DuplicateId);

    let mut non_adjacent = encode(&[sample(3, 1), sample(1, 1), sample(2, 1)]).unwrap();
    let third_record_start = encode(&[sample(3, 1), sample(1, 1)]).unwrap().len();
    non_adjacent[third_record_start] = 3;
    assert_eq!(decode(&non_adjacent).unwrap_err(), Error::DuplicateId);

    // Out-of-order distinct IDs round-trip with preserved order.
    let ordered = decode(&encode(&[sample(10, 1), sample(2, 1), sample(7, 1)]).unwrap()).unwrap();
    assert_eq!(
        ordered.iter().map(Entry::id).collect::<Vec<_>>(),
        [10, 2, 7]
    );

    let mut entries: Vec<_> = (0..256).map(|id| sample(id, 1)).collect();
    assert_eq!(decode(&encode(&entries).unwrap()).unwrap().len(), 256);
    entries.push(sample(256, 1));
    assert_eq!(encode(&entries), Err(Error::Oversized));

    for over_entries in [257_u16, u16::MAX] {
        let header = postcard::to_extend(
            &Header {
                version: VERSION,
                pipeline: PIPELINE,
                entries: over_entries,
            },
            Vec::new(),
        )
        .unwrap();
        assert_eq!(decode(&header).unwrap_err(), Error::Oversized);
    }
    let truncated_256 = postcard::to_extend(
        &Header {
            version: VERSION,
            pipeline: PIPELINE,
            entries: 256,
        },
        Vec::new(),
    )
    .unwrap();
    assert_eq!(decode(&truncated_256).unwrap_err(), Error::Invalid);

    // Exact MAX_BYTES (1_048_576) round-trips; MAX_BYTES + 1 fails Oversized in both directions.
    // Header = 61 B; 63*32 + 1*31 = 2047 embeddings = 1_048_064 B; remaining metadata budget = 451 B.
    // 64 records x (id:1 + label_len:1 + unix_seconds:1 + embeddings:1) = 256 B fixed overhead,
    // leaving 195 B across 64 labels: 63 x 3 B ("aaa") + 1 x 6 B ("aaaaaa") = 195 B.
    let vector = Embedding::normalize([1.; 128]).unwrap();
    let mut exact: Vec<Entry> = (0..63)
        .map(|id| Entry::new(id, "aaa".into(), 1, vec![vector.clone(); 32]).unwrap())
        .collect();
    exact.push(Entry::new(63, "aaaaaa".into(), 1, vec![vector.clone(); 31]).unwrap());
    let encoded_exact = encode(&exact).unwrap();
    assert_eq!(encoded_exact.len(), MAX_BYTES);
    assert_eq!(decode(&encoded_exact).unwrap().len(), 64);

    exact[63] = Entry::new(63, "aaaaaaa".into(), 1, vec![vector; 31]).unwrap();
    assert_eq!(encode(&exact), Err(Error::Oversized));
    assert_eq!(
        decode(&vec![0; MAX_BYTES + 1]).unwrap_err(),
        Error::Oversized
    );
}
