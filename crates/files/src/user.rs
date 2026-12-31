//! Account names and their enrollment file names.

use blake2::{Blake2b512, Digest};
use std::{fmt::Write as _, io, str::FromStr};

const MAX_NAME_BYTES: usize = 251;

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct UserName(String);

impl UserName {
    #[must_use]
    pub fn as_str(&self) -> &str {
        &self.0
    }

    #[must_use]
    pub fn pending_write(&self) -> String {
        format!(".{}.write", self.filename())
    }

    #[must_use]
    pub fn pending_removal(&self) -> String {
        format!(".{}.remove", self.filename())
    }

    /// Whether a directory entry is any account's [`Self::pending_write`] or
    /// [`Self::pending_removal`].
    #[must_use]
    pub fn is_pending(entry: &[u8]) -> bool {
        entry.starts_with(b".")
            && (entry.ends_with(b".bin.write") || entry.ends_with(b".bin.remove"))
    }

    #[must_use]
    pub fn filename(&self) -> String {
        // Encode exact account bytes in a case-stable alphabet even on casefolded storage.
        let mut name = String::with_capacity(132);
        for byte in Blake2b512::digest(self.0.as_bytes()) {
            write!(name, "{byte:02x}").expect("formatting into a String cannot fail");
        }
        name.push_str(".bin");
        name
    }
}

impl FromStr for UserName {
    type Err = io::Error;

    fn from_str(name: &str) -> Result<Self, Self::Err> {
        let valid = !name.is_empty()
            && name.len() <= MAX_NAME_BYTES
            && !name.starts_with(['.', '-'])
            && !name.contains("..")
            && name.chars().all(|character| {
                !matches!(character, '/' | '\\')
                    && !character.is_control()
                    && !character.is_whitespace()
            });

        if valid {
            Ok(Self(name.to_owned()))
        } else {
            Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "invalid user name",
            ))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn validates_names_and_produces_single_component_filenames() {
        for name in ["alice", "alice@example.com", "用户"] {
            let parsed = name.parse::<UserName>().unwrap();
            assert_eq!(parsed.as_str(), name);
            assert_eq!(parsed.filename().len(), 132);
            assert_eq!(&parsed.filename()[128..], ".bin");
            assert!(!parsed.filename().contains('/'));
            assert!(UserName::is_pending(parsed.pending_write().as_bytes()));
            assert!(UserName::is_pending(parsed.pending_removal().as_bytes()));
            assert!(!UserName::is_pending(parsed.filename().as_bytes()));
        }

        assert!(!UserName::is_pending(b"other.bin.write"));

        for name in [
            "",
            "alice/bob",
            "alice\\bob",
            "../alice",
            "alice..bob",
            ".alice",
            "-h",
            "--help",
            "alice bob",
            "alice\tbob",
            "alice\nbob",
            "a\u{0085}b",
            "a\u{00a0}b",
            "a\u{2003}b",
            "a\u{0080}b",
            "a\0b",
        ] {
            assert!(name.parse::<UserName>().is_err(), "accepted {name:?}");
        }
    }

    #[test]
    fn exact_account_bytes_remain_distinct_on_casefolded_storage() {
        let key = |s: &str| s.parse::<UserName>().unwrap().filename().to_lowercase();
        assert_eq!(
            key("abc"),
            "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1\
            7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923.bin"
        );
        assert_ne!(key("alice"), key("Alice"));
        assert_ne!(key("é"), key("e\u{301}"));
    }

    #[test]
    fn preserves_the_account_name_byte_limit() {
        let maximum = "a".repeat(MAX_NAME_BYTES);
        let parsed = maximum.parse::<UserName>().unwrap();
        assert_eq!(parsed.as_str(), maximum);
        assert!(format!("{maximum}a").parse::<UserName>().is_err());

        let multibyte = "é".repeat(MAX_NAME_BYTES / 2);
        assert!(multibyte.parse::<UserName>().is_ok());
        let too_many_bytes = format!("{multibyte}é");
        assert!(too_many_bytes.len() > MAX_NAME_BYTES);
        assert!(too_many_bytes.parse::<UserName>().is_err());
    }
}
