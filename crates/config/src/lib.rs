//! Read-only TOML schema shared by configuration checks and authentication.
//!
//! Unknown keys and invalid values are errors, never replaced by defaults. The camera format, the
//! detector and the recognition models are fixed, so they have no settings.
#![forbid(unsafe_code)]

mod device;

pub use device::DevicePath;
use serde::{Deserialize, Deserializer, de};
use std::{fmt::Write as _, ops::RangeInclusive, path::Path, time::Duration};

pub const MAX_BYTES: usize = 1024 * 1024;
const TIMEOUT_SECONDS: RangeInclusive<u64> = 1..=300;
const DARK_PERCENT: RangeInclusive<f64> = 0.0..=99.9;
// The floor limits a typing mistake.
const MATCH_SCORE: RangeInclusive<f32> = 0.4..=1.0;

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("configuration exceeds {} bytes", MAX_BYTES)]
    TooLarge,
    #[error("expected nonblank UTF-8 configuration without NUL bytes")]
    InvalidText,
    #[error("invalid configuration: {0}")]
    InvalidToml(#[from] toml::de::Error),
}

/// Declares each setting once: its key, type, default and description.
/// `Config`, its sections, their defaults, [`template`] and howdy-next.toml(5) use this list.
macro_rules! settings {
    ($(
        $section:ident: $name:ident {$(
            $(#[doc = $doc:literal])+
            $(#[serde($($serde:tt)*)])?
            $key:ident: $type:ty = $default:expr,
        )+}
    )+) => {
        #[derive(Debug, Default, Deserialize)]
        #[serde(default, deny_unknown_fields)]
        pub struct Config {$(
            #[serde(deserialize_with = "section")]
            pub $section: $name,
        )+}

        $(
            #[derive(Debug, Deserialize)]
            #[serde(default, deny_unknown_fields)]
            pub struct $name {$(
                $(#[doc = $doc])+
                $(#[serde($($serde)*)])?
                pub $key: $type,
            )+}

            impl Default for $name {
                fn default() -> Self {
                    Self {$($key: $default,)+}
                }
            }
        )+

        /// Every setting, in the order of the packaged file.
        #[must_use]
        pub fn reference() -> Vec<Reference> {
            let defaults = Config::default();
            vec![$($(Reference {
                section: stringify!($section),
                key: stringify!($key),
                description: concat!($($doc),+).trim_start(),
                default: defaults.$section.$key.toml(),
                rule: defaults.$section.$key.rule(),
            },)+)+]
        }
    };
}

/// What the manual says about one setting.
#[derive(Debug)]
pub struct Reference {
    pub section: &'static str,
    pub key: &'static str,
    pub description: &'static str,
    /// As written in TOML.
    pub default: String,
    /// The accepted values and the default.
    pub rule: String,
}

const HEADER: &str = "\
# See \"man howdy-next.toml\" for the settings. Commented values are the defaults.
# Check changes with: sudo howdy-next test
";

/// The packaged `config.toml`: every setting, commented out at its default.
#[must_use]
pub fn template() -> String {
    let mut text = HEADER.to_owned();
    let mut section = "";
    for setting in reference() {
        if setting.section != section {
            section = setting.section;
            let _ = writeln!(text, "\n[{section}]");
        }
        let _ = writeln!(text, "#{} = {}", setting.key, setting.default);
    }
    text
}

settings! {
    core: Core {
        /// Skip face verification entirely.
        disabled: bool = false,
        /// Skip face verification in SSH sessions. This is a convenience, not a security boundary.
        abort_if_ssh: bool = true,
        /// Skip face verification while the laptop lid is closed.
        abort_if_lid_closed: bool = true,
        /// Announce when face verification starts.
        detection_notice: bool = false,
        /// Do not announce a successful match.
        no_confirmation: bool = false,
    }
    video: Video {
        /// Camera to use. Required: no camera is guessed. Prefer an infrared camera and its name
        /// in /dev/v4l/by-path. A color and an infrared camera in one device can share a name in
        /// /dev/v4l/by-id, which can then switch between them at any time.
        device_path: Option<DevicePath> = None,
        /// Seconds to look for a face.
        #[serde(deserialize_with = "timeout")]
        timeout: Duration = Duration::from_secs(4),
        /// Turn the image if the camera is mounted sideways: 0 keeps it upright, 1 tries upright
        /// and both sides, 2 tries both sides, 3 turns it upside down.
        rotate: Rotate = Rotate::Upright,
        /// Explain a missing camera in command-line errors.
        warn_no_device: bool = true,
        /// Reject a face when more than this percentage of it is dark.
        dark_threshold: DarkThreshold = DarkThreshold::default(),
    }
    face: Face {
        /// Lowest similarity accepted as a match. The test command of howdy-next(1) shows live
        /// scores for your camera. Lower values make it easier for someone else to log in as you.
        match_threshold: MatchThreshold = MatchThreshold::default(),
    }
    debug: Diagnostics {
        /// Log the time, score and frame counts of each match.
        end_report: bool = false,
    }
}

trait Setting {
    /// This value as it is written in TOML.
    fn toml(&self) -> String;
    /// The accepted values, and this one as the default.
    fn rule(&self) -> String;
}

fn range<T: std::fmt::Display>(range: &RangeInclusive<T>, default: &impl Setting) -> String {
    format!(
        "Range: {}..{}. Default: {}.",
        range.start(),
        range.end(),
        default.toml()
    )
}

impl Setting for bool {
    fn toml(&self) -> String {
        self.to_string()
    }

    fn rule(&self) -> String {
        format!("Values: true, false. Default: {self}.")
    }
}

impl Setting for Duration {
    fn toml(&self) -> String {
        self.as_secs().to_string()
    }

    fn rule(&self) -> String {
        range(&TIMEOUT_SECONDS, self)
    }
}

impl Setting for DarkThreshold {
    fn toml(&self) -> String {
        format!("{:?}", self.percent())
    }

    fn rule(&self) -> String {
        range(&DARK_PERCENT, self)
    }
}

impl Setting for MatchThreshold {
    fn toml(&self) -> String {
        self.to_string()
    }

    fn rule(&self) -> String {
        range(&MATCH_SCORE, self)
    }
}

impl Setting for Rotate {
    fn toml(&self) -> String {
        (*self as u8).to_string()
    }

    fn rule(&self) -> String {
        range(&(Self::Upright as u8..=Self::UpsideDown as u8), self)
    }
}

impl Setting for Option<DevicePath> {
    fn toml(&self) -> String {
        let example = Path::new("/dev/v4l/by-path/...");
        let path = self.as_ref().map_or(example, DevicePath::as_path);
        format!("\"{}\"", path.display())
    }

    fn rule(&self) -> String {
        "Accepted: /dev/videoN, /dev/v4l/by-path/NAME, /dev/v4l/by-id/NAME. No default.".to_owned()
    }
}

impl Config {
    /// Validate the complete bounded file, without resolving a device or accessing PAM.
    ///
    /// # Errors
    /// Rejects oversized or invalid text, unknown settings and invalid values.
    pub fn parse(bytes: &[u8]) -> Result<Self, Error> {
        if bytes.len() > MAX_BYTES {
            return Err(Error::TooLarge);
        }
        let text = str::from_utf8(bytes).map_err(|_| Error::InvalidText)?;
        if text
            .strip_prefix('\u{feff}')
            .unwrap_or(text)
            .trim()
            .is_empty()
            || text.contains('\0')
        {
            return Err(Error::InvalidText);
        }
        Ok(toml::from_str(text)?)
    }
}

// Derived struct visitors also accept positional arrays, including empty defaults.
fn section<'de, D: Deserializer<'de>, T: Deserialize<'de>>(input: D) -> Result<T, D::Error> {
    struct Table<T>(std::marker::PhantomData<T>);

    impl<'de, T: Deserialize<'de>> de::Visitor<'de> for Table<T> {
        type Value = T;

        fn expecting(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
            f.write_str("a configuration table")
        }

        fn visit_map<A: de::MapAccess<'de>>(self, map: A) -> Result<T, A::Error> {
            T::deserialize(de::value::MapAccessDeserializer::new(map))
        }
    }

    input.deserialize_map(Table(std::marker::PhantomData))
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(try_from = "u8")]
pub enum Rotate {
    Upright,
    UprightAndSideways,
    Sideways,
    UpsideDown,
}

impl TryFrom<u8> for Rotate {
    type Error = &'static str;

    fn try_from(value: u8) -> Result<Self, Self::Error> {
        [
            Self::Upright,
            Self::UprightAndSideways,
            Self::Sideways,
            Self::UpsideDown,
        ]
        .into_iter()
        .find(|&mode| mode as u8 == value)
        .ok_or("expected rotate of 0..=3")
    }
}

#[derive(Debug, Clone, Copy, Deserialize)]
#[serde(try_from = "f64")]
pub struct DarkThreshold(f64);

impl DarkThreshold {
    #[must_use]
    pub const fn percent(self) -> f64 {
        self.0
    }
}

impl Default for DarkThreshold {
    fn default() -> Self {
        Self(75.0)
    }
}

impl TryFrom<f64> for DarkThreshold {
    type Error = String;

    fn try_from(value: f64) -> Result<Self, Self::Error> {
        if DARK_PERCENT.contains(&value) {
            // Normalize -0.0 to +0.0 so formatted diagnostics never emit negative zero.
            Ok(Self(if value == 0.0 { 0.0 } else { value }))
        } else {
            Err(format!(
                "expected dark_threshold of {DARK_PERCENT:?} percent"
            ))
        }
    }
}

/// Lowest cosine similarity that authenticates.
#[derive(Debug, Clone, Copy, Deserialize)]
#[serde(try_from = "f32")]
pub struct MatchThreshold(f32);

impl MatchThreshold {
    #[must_use]
    pub fn accepts(self, score: f32) -> bool {
        score >= self.0
    }
}

impl std::fmt::Display for MatchThreshold {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{:?}", self.0)
    }
}

impl Default for MatchThreshold {
    fn default() -> Self {
        Self(0.65)
    }
}

impl TryFrom<f32> for MatchThreshold {
    type Error = String;

    fn try_from(value: f32) -> Result<Self, Self::Error> {
        if MATCH_SCORE.contains(&value) {
            Ok(Self(value))
        } else {
            Err(format!("expected match_threshold of {MATCH_SCORE:?}"))
        }
    }
}

fn timeout<'de, D: Deserializer<'de>>(input: D) -> Result<Duration, D::Error> {
    let seconds = u64::deserialize(input)?;
    if TIMEOUT_SECONDS.contains(&seconds) {
        Ok(Duration::from_secs(seconds))
    } else {
        Err(de::Error::custom(format!(
            "expected timeout of {TIMEOUT_SECONDS:?} seconds"
        )))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defaults_are_shared_by_absent_and_partial_sections() {
        for source in [
            "# defaults",
            "\u{feff}# defaults",
            "[core]\n[video]\n[debug]",
            "core.disabled = false",
        ] {
            let config = Config::parse(source.as_bytes()).unwrap();
            assert!(config.core.abort_if_ssh && config.core.abort_if_lid_closed);
            assert!(
                !config.core.disabled
                    && !config.core.detection_notice
                    && !config.core.no_confirmation
            );
            assert!(config.video.device_path.is_none());
            assert_eq!(config.video.timeout, Duration::from_secs(4));
            assert_eq!(config.video.rotate, Rotate::Upright);
            assert!((config.video.dark_threshold.percent() - 75.0).abs() < f64::EPSILON);
            assert!(config.video.warn_no_device && !config.debug.end_report);
        }
    }

    #[test]
    fn packaged_configuration_states_the_defaults() {
        let packaged = template();
        let defaults = format!("{:?}", Config::default());
        assert_eq!(
            format!("{:?}", Config::parse(packaged.as_bytes()).unwrap()),
            defaults
        );
        // Settings are commented without a space; prose has one.
        let enabled: String = packaged
            .lines()
            .filter(|line| !line.starts_with("#device_path"))
            .map(|line| match line.strip_prefix('#') {
                Some(setting) if !setting.starts_with(' ') => format!("{setting}\n"),
                _ => format!("{line}\n"),
            })
            .collect();
        assert_eq!(
            format!("{:?}", Config::parse(enabled.as_bytes()).unwrap()),
            defaults
        );
        assert!(packaged.contains(
            "\n\n[video]\n#device_path = \"/dev/v4l/by-path/...\"\n#timeout = 4\n#rotate = 0\n"
        ));
        assert!(
            packaged.contains("\n#dark_threshold = 75.0\n")
                && packaged.contains("\n#match_threshold = 0.65\n")
        );
        // Descriptions belong in the manual.
        assert!(!packaged.lines().skip(2).any(|line| line.starts_with("# ")));
    }

    #[test]
    fn the_reference_states_the_enforced_values() {
        let reference = reference();
        for (key, rule) in [
            ("disabled", "Values: true, false. Default: false."),
            ("abort_if_ssh", "Values: true, false. Default: true."),
            ("timeout", "Range: 1..300. Default: 4."),
            ("rotate", "Range: 0..3. Default: 0."),
            ("dark_threshold", "Range: 0..99.9. Default: 75.0."),
            ("match_threshold", "Range: 0.4..1. Default: 0.65."),
        ] {
            let setting = reference.iter().find(|setting| setting.key == key).unwrap();
            assert_eq!(setting.rule, rule);
        }
        for setting in reference {
            let text = setting.description;
            assert!(text.ends_with('.') && !text.contains("  "), "{text}");
        }
    }

    #[test]
    fn settings_are_typed_without_opening_devices() {
        for seconds in [1, 300] {
            let source = format!(
                "[video]\ntimeout = {seconds}\ndevice_path = '/dev/v4l/by-id/test-camera'\nwarn_no_device = false\n[core]\ndisabled = true\nabort_if_ssh = false\nabort_if_lid_closed = false\ndetection_notice = true\nno_confirmation = true\n[debug]\nend_report = true"
            );
            let config = Config::parse(source.as_bytes()).unwrap();
            assert_eq!(config.video.timeout, Duration::from_secs(seconds));
            assert_eq!(
                config.video.device_path.unwrap().as_path(),
                Path::new("/dev/v4l/by-id/test-camera")
            );
            assert!(!config.video.warn_no_device);
            assert!(
                config.core.disabled
                    && !config.core.abort_if_ssh
                    && !config.core.abort_if_lid_closed
                    && config.core.detection_notice
                    && config.core.no_confirmation
                    && config.debug.end_report
            );
        }
    }

    #[test]
    fn dark_threshold_accepts_integer_and_float_percentages() {
        for (value, expected) in [
            ("0", 0.0),
            ("0.0", 0.0),
            ("-0.0", 0.0),
            ("42", 42.0),
            ("99.9", 99.9),
        ] {
            let config =
                Config::parse(format!("video.dark_threshold = {value}").as_bytes()).unwrap();
            let pct = config.video.dark_threshold.percent();
            assert!((pct - expected).abs() < f64::EPSILON);
            assert!(!pct.is_sign_negative(), "negative zero for {value}");
        }
        assert!(
            !DarkThreshold::try_from(-0.0)
                .unwrap()
                .percent()
                .is_sign_negative()
        );
        for bad in [
            -0.0001,
            99.9001,
            100.0,
            f64::NAN,
            f64::INFINITY,
            f64::NEG_INFINITY,
        ] {
            assert!(DarkThreshold::try_from(bad).is_err(), "{bad}");
        }
    }

    #[test]
    fn dark_threshold_rejects_invalid_values_with_value_spans() {
        for value in [
            "-0.1",
            "-1",
            "100",
            "99.9001",
            "99.91",
            "inf",
            "+inf",
            "-inf",
            "nan",
            "+nan",
            "-nan",
            "1e309",
            "-1e309",
            "9223372036854775807",
            "-9223372036854775808",
            "18446744073709551615",
            "18446744073709551616",
            "'75'",
            "true",
            "[]",
            "{}",
            "2026-01-01",
        ] {
            let source = format!("video.dark_threshold = {value}");
            let Err(Error::InvalidToml(error)) = Config::parse(source.as_bytes()) else {
                panic!("accepted invalid dark threshold {value}");
            };
            assert_eq!(&source[error.span().unwrap()], value);
        }
    }

    #[test]
    fn match_threshold_is_bounded_and_inclusive() {
        let parse =
            |value: &str| Config::parse(format!("face.match_threshold = {value}").as_bytes());
        for (value, below) in [
            ("0.4", 0.399),
            ("0.72", 0.719),
            ("1", 0.999),
            ("1.0", 0.999),
        ] {
            let threshold = parse(value).unwrap().face.match_threshold;
            assert!(threshold.accepts(value.parse().unwrap()) && !threshold.accepts(below));
            assert!(!threshold.accepts(f32::NAN));
        }
        for value in [
            "0.399", "0", "-0.7", "1.001", "65", "nan", "inf", "'0.7'", "true",
        ] {
            assert!(parse(value).is_err(), "{value}");
        }
    }

    #[test]
    fn rotate_maps_its_documented_numbers() {
        let parse = |value: &str| Config::parse(format!("video.rotate = {value}").as_bytes());
        for (value, expected) in [
            ("0", Rotate::Upright),
            ("1", Rotate::UprightAndSideways),
            ("2", Rotate::Sideways),
            ("3", Rotate::UpsideDown),
        ] {
            let rotate = parse(value).unwrap().video.rotate;
            assert_eq!((rotate, rotate.toml().as_str()), (expected, value));
        }
        for value in ["4", "-1", "256", "1.0", "'1'", "true"] {
            assert!(parse(value).is_err(), "{value}");
        }
    }

    #[test]
    fn semantic_errors_point_to_the_invalid_value() {
        let source = "[video]\n\ntimeout = 301";
        let Err(Error::InvalidToml(error)) = Config::parse(source.as_bytes()) else {
            panic!("accepted invalid timeout");
        };
        assert_eq!(&source[error.span().unwrap()], "301");
    }

    #[test]
    fn sections_must_be_tables_not_positional_structs() {
        for name in ["core", "video", "face", "debug"] {
            for value in ["[]", "[true]", "[true, 'ignored']", "[{}]"] {
                let source = format!("{name} = {value}");
                assert!(Config::parse(source.as_bytes()).is_err(), "{source}");
            }
        }
    }

    #[test]
    fn a_byte_order_mark_is_not_configuration() {
        for source in ["\u{feff}", "\u{feff} \r\n"] {
            assert!(matches!(
                Config::parse(source.as_bytes()),
                Err(Error::InvalidText)
            ));
        }
    }

    #[test]
    fn never_fall_back_on_invalid_configuration() {
        for source in [
            "[unknown]",
            "[Core]\ndisabled = true",
            "[core]\ndisabled = 'true'",
            "core.disabled = 1",
            "core.disabeld = true",
            "[[core]]",
            "core = true",
            "core = 1",
            "core = 'x'",
            "core = 2026-01-01",
            "[core\n",
            "[core] x",
            "video.timeout = 4 garbage",
            "[video]\ntimeout = 1\n[video]\nwarn_no_device = false",
            "video.timeout = 1\n[video]\nwarn_no_device = false",
            "\u{feff}\u{feff}# double bom",
            " \u{feff}# non-leading bom",
            "video.unknown = 1",
            "video.max_height = 320",
            "video.exposure = 100",
            "face.yunet_score_threshold = 0.9",
            "debug.unknown = 1",
            "[face]\nsface_threshold = 0.6942",
            "video.device_path = ''",
            "video.device_path = 'none'",
            "video.device_path = '/dev/../dev/video0'",
            "video.device_path = \"/dev/v4l/by-id/a\\u0000b\"",
            "video.timeout = 0",
            "video.timeout = 301",
            "video.timeout = -1",
            "video.timeout = 1.0",
            "video.timeout = 1.5",
            "video.timeout = true",
            "video.timeout = '1'",
            "video.timeout = 010",
            "video.timeout = 08",
            "video.timeout = 18446744073709551615",
            "video.timeout = 18446744073709551616",
            "video.timeout = -9223372036854775808",
            "video.timeout = 1\nvideo.timeout = 2",
        ] {
            assert!(
                matches!(Config::parse(source.as_bytes()), Err(Error::InvalidToml(_))),
                "{source}"
            );
        }
        for source in [
            b"".as_slice(),
            b" \r\n",
            b"\0",
            b"\0[core]\n",
            b"[core]\0disabled = true",
            b"#\0",
            b"#\xff",
        ] {
            assert!(matches!(Config::parse(source), Err(Error::InvalidText)));
        }
        let mut source = vec![b'#'; MAX_BYTES];
        assert!(Config::parse(&source).is_ok());
        source.push(b'#');
        assert!(matches!(Config::parse(&source), Err(Error::TooLarge)));
    }
}
