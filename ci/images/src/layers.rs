use crate::Result;
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::fs::{self, File};
use std::io::{self, BufReader, Read};
use std::path::{Component, Path};
use tar::Archive;

pub(super) fn hex_id(id: &str) -> bool {
    id.len() == 64 && id.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

// docker-dir with compression disabled exposes each original tar by its diff ID.
// Check every layer, including files hidden by a later whiteout.
pub(super) fn check(dir: &Path, id: &str, expected: &[Value]) -> Result<()> {
    let manifest: Value = serde_json::from_slice(&fs::read(dir.join("manifest.json"))?)?;
    let layers = manifest["layers"].as_array().ok_or("missing layers")?;
    if !hex_id(id)
        || expected.is_empty()
        || layers.len() != expected.len()
        || manifest["schemaVersion"] != 2
        || manifest["config"]["digest"] != format!("sha256:{id}")
        || format!("{:x}", Sha256::digest(fs::read(dir.join(id))?)) != id
    {
        return Err("export does not match local image".into());
    }
    for (layer, diff) in layers.iter().zip(expected) {
        let hash = diff
            .as_str()
            .and_then(|d| d.strip_prefix("sha256:"))
            .filter(|d| hex_id(d))
            .ok_or("invalid diff ID")?;
        if layer["digest"] != *diff
            || layer["mediaType"] != "application/vnd.docker.image.rootfs.diff.tar"
        {
            return Err(format!("expected uncompressed layer {hash}").into());
        }
        let file = File::open(dir.join(hash))?;
        if layer["size"] != file.metadata()?.len() || inspect_layer(BufReader::new(file))? != hash {
            return Err(format!("corrupt layer {hash}").into());
        }
    }
    Ok(())
}

struct HashReader<R>(R, Sha256);

impl<R: Read> Read for HashReader<R> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        let n = self.0.read(buf)?;
        self.1.update(&buf[..n]);
        Ok(n)
    }
}

fn inspect_layer(input: impl Read) -> Result<String> {
    let mut archive = Archive::new(HashReader(input, Sha256::new()));
    for entry in archive.entries()? {
        let entry = entry?;
        let path = entry.path()?;
        let kind = entry.header().entry_type();
        let mut parts = path.components().peekable();
        while let Some(part) = parts.next() {
            let last = parts.peek().is_none();
            let unsafe_path = match part {
                Component::Normal(name)
                    if name == "private-keys-v1.d" || name == "openpgp-revocs.d" =>
                {
                    !last || !kind.is_dir()
                }
                Component::Normal(name) if name == "secring.gpg" => {
                    !last || !kind.is_file() || entry.size() != 0
                }
                Component::Normal(_) | Component::CurDir => false,
                _ => true,
            };
            if unsafe_path {
                return Err(format!("unsafe signing material or path {path:?}").into());
            }
        }
    }
    // tar stops at the first zero block. Hash the rest and reject hidden archives.
    let mut reader = archive.into_inner();
    let mut buf = [0; 8192];
    let mut bytes = 0u64;
    loop {
        let n = reader.read(&mut buf)?;
        if n == 0 {
            break;
        }
        if buf[..n].iter().any(|&b| b != 0) {
            return Err("nonzero data after tar terminator".into());
        }
        bytes += n as u64;
    }
    if bytes == 0 || !bytes.is_multiple_of(512) {
        return Err("truncated tar ending".into());
    }
    Ok(format!("{:x}", reader.1.finalize()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use tar::{Builder, EntryType, Header};

    fn tar(path: &str, kind: EntryType, data: &[u8]) -> Vec<u8> {
        let mut archive = Builder::new(Vec::new());
        let mut header = Header::new_gnu();
        header.set_entry_type(kind);
        header.set_size(data.len() as u64);
        archive.append_data(&mut header, path, data).unwrap();
        archive.into_inner().unwrap()
    }

    #[test]
    fn binds_config_order_and_complete_layer_bytes() {
        let dir = tempfile::tempdir().unwrap();
        let save = |bytes: &[u8]| {
            let hash = format!("{:x}", Sha256::digest(bytes));
            fs::write(dir.path().join(&hash), bytes).unwrap();
            hash
        };
        let id = save(b"config");
        let a = tar("private-keys-v1.d", EntryType::Directory, b"");
        let mut b = tar("secring.gpg", EntryType::Regular, b"");
        b.extend([0; 512]);
        let entries = [&a, &b].map(|bytes| json!({"digest": format!("sha256:{}", save(bytes)), "size": bytes.len(), "mediaType":"application/vnd.docker.image.rootfs.diff.tar"}));
        let path = dir.path().join("manifest.json");
        fs::write(
            &path,
            json!({"schemaVersion":2,"config":{"digest":format!("sha256:{id}")},"layers":entries})
                .to_string(),
        )
        .unwrap();
        let [first, second] = entries.map(|e| e["digest"].clone());
        let verify = |ids: &[Value]| check(dir.path(), &id, ids);
        let ids = [first.clone(), second.clone()];
        verify(&ids).unwrap();
        for bad in [
            vec![],
            vec![first.clone()],
            vec![second, first.clone()],
            vec![first.clone(), first],
            vec![Value::Null, json!("../")],
        ] {
            assert!(verify(&bad).is_err());
        }
        let file = dir.path().join(save(&b));
        b.extend([0; 512]);
        fs::write(&file, &b).unwrap();
        assert!(verify(&ids).is_err());
        b.truncate(b.len() - 512);
        b[0] ^= 1;
        fs::write(&file, &b).unwrap();
        assert!(verify(&ids).is_err());
        b[0] ^= 1;
        fs::write(file, b).unwrap();
        fs::write(dir.path().join(&id), b"different").unwrap();
        assert!(verify(&ids).is_err());
    }

    #[test]
    fn rejects_malformed_layers_and_signing_material() {
        let mut hidden = tar("safe", EntryType::Regular, b"");
        hidden.extend(tar("secring.gpg", EntryType::Regular, b"key"));
        for data in [&[][..], &[0; 512], &[1; 1024], &hidden] {
            assert!(inspect_layer(data).is_err());
        }
        for (path, kind) in [
            ("etc/secring.gpg", EntryType::Regular),
            ("etc/private-keys-v1.d/key", EntryType::Regular),
            ("etc/openpgp-revocs.d/subdir", EntryType::Directory),
            ("etc/secring.gpg", EntryType::Symlink),
            ("etc/private-keys-v1.d", EntryType::Symlink),
            ("etc/openpgp-revocs.d", EntryType::Symlink),
        ] {
            assert!(
                inspect_layer(&tar(path, kind, b"key")[..]).is_err(),
                "{path}"
            );
        }
    }
}
