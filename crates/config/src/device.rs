//! The spelling of a camera path. It is accepted or rejected as written, never normalized, and says
//! nothing about the device behind it.

use serde::Deserialize;
use std::path::{Path, PathBuf};
use std::str::FromStr;

#[derive(Clone, Debug, PartialEq, Eq, Deserialize)]
#[serde(try_from = "String")]
pub struct DevicePath {
    path: PathBuf,
}

impl DevicePath {
    #[must_use]
    pub fn is_direct(value: &str) -> bool {
        value.strip_prefix("/dev/video").is_some_and(|number| {
            !number.starts_with('+')
                && (number == "0" || !number.starts_with('0'))
                && number.parse::<u32>().is_ok()
        })
    }

    #[must_use]
    pub fn as_path(&self) -> &Path {
        &self.path
    }
}

impl FromStr for DevicePath {
    type Err = &'static str;

    fn from_str(value: &str) -> Result<Self, Self::Err> {
        if value.chars().any(char::is_control) {
            return Err("device path contains a control character");
        }

        let direct = Self::is_direct(value);
        let persistent = ["/dev/v4l/by-path/", "/dev/v4l/by-id/"]
            .iter()
            .find_map(|prefix| value.strip_prefix(prefix))
            .is_some_and(|component| {
                !component.is_empty()
                    && component != "."
                    && component != ".."
                    && !component.contains('/')
                    && component.len() <= 255
            });

        if direct || persistent {
            Ok(Self {
                path: PathBuf::from(value),
            })
        } else {
            Err("device path must be /dev/videoN or one /dev/v4l/by-path|by-id entry")
        }
    }
}

impl TryFrom<String> for DevicePath {
    type Error = &'static str;

    fn try_from(value: String) -> Result<Self, Self::Error> {
        Self::from_str(&value)
    }
}

#[cfg(test)]
mod tests {
    use super::DevicePath;
    use std::path::Path;
    use std::str::FromStr;

    #[test]
    fn parses_supported_paths_without_normalizing() {
        let cases = [
            ("/dev/video0", true),
            ("/dev/video4294967295", true),
            (
                "/dev/v4l/by-path/pci-0000:00:14.0-usb-0:1:1.0-video-index0",
                true,
            ),
            ("/dev/v4l/by-id/usb-camera", true),
            ("/dev/v4l/by-id/กล้อง-0", true),
            ("", false),
            ("none", false),
            ("0", false),
            ("..", false),
            ("dev/video0", false),
            ("../dev/video0", false),
            ("/dev/null", false),
            ("/tmp/video0", false),
            ("/fake/dev/video0", false),
            ("//dev/video0", false),
            ("/dev//video0", false),
            ("/dev/video", false),
            ("/dev/video00", false),
            ("/dev/video01", false),
            ("/dev/video0/", false),
            ("/dev/video4294967296", false),
            ("/dev/video+0", false),
            ("/dev/video+1", false),
            ("/dev/video-1", false),
            ("/dev/v4l/by-id/", false),
            ("/dev/v4l/by-id/.", false),
            ("/dev/v4l/by-id/..", false),
            ("/dev/v4l/by-id/cam/", false),
            ("/dev/v4l/by-id//cam", false),
            ("/dev/v4l/by-id/../video0", false),
            ("/dev/v4l/by-id/nested/name", false),
            ("/dev/v4l/by-path/", false),
            ("/dev/v4l/by-path/.", false),
            ("/dev/v4l/by-path/..", false),
            ("/dev/v4l/by-path/a/b", false),
            ("/dev/v4l/by-id/name\0", false),
            ("/dev/v4l/by-id/name\r", false),
            ("/dev/v4l/by-id/name\n", false),
            ("/dev/v4l/by-id/name\t", false),
            ("/dev/v4l/by-id/name\x1b", false),
            ("/dev/v4l/by-id/name\x7f", false),
            ("/dev/v4l/by-id/name\u{0085}", false),
            ("/dev/v4l/by-id/name\u{009b}", false),
        ];

        for (value, accepted) in cases {
            assert_eq!(DevicePath::from_str(value).is_ok(), accepted, "{value:?}");
        }

        assert!(DevicePath::is_direct("/dev/video0"));
        assert!(DevicePath::is_direct("/dev/video4294967295"));
        for not_direct in [
            "/dev/video",
            "/dev/video00",
            "/dev/video01",
            "/dev/video+1",
            "/dev/video-1",
            "/dev/video4294967296",
            "/dev/v4l/by-id/usb-camera",
        ] {
            assert!(!DevicePath::is_direct(not_direct), "{not_direct:?}");
        }

        let value = "/dev/video2";
        assert_eq!(
            DevicePath::from_str(value).unwrap().as_path(),
            Path::new(value)
        );
    }

    #[test]
    fn enforces_255_utf8_byte_persistent_filename_limit() {
        let exact_ascii = format!("/dev/v4l/by-id/{}", "x".repeat(255));
        assert!(DevicePath::from_str(&exact_ascii).is_ok());
        let over_ascii = format!("/dev/v4l/by-id/{}", "x".repeat(256));
        assert!(DevicePath::from_str(&over_ascii).is_err());

        // 127 x 2-byte UTF-8 chars = 254 bytes (accepted); 128 x 2 bytes = 256 bytes (rejected).
        let exact_utf8 = format!("/dev/v4l/by-id/{}", "é".repeat(127));
        assert!(DevicePath::from_str(&exact_utf8).is_ok());
        let over_utf8 = format!("/dev/v4l/by-id/{}", "é".repeat(128));
        assert!(DevicePath::from_str(&over_utf8).is_err());
    }
}
