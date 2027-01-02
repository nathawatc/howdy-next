//! Validation of configured install paths for `build.rs`.

/// An absolute path without redundant slashes. The root directory becomes an empty string, so
/// that a prefix of `/` yields `/bin` and not `//bin`. A relative path is below the prefix.
pub fn resolve(prefix: Option<&str>, value: &str) -> Result<String, &'static str> {
    // The shell and C strings must all carry the path unchanged.
    if value.contains(|c: char| c.is_control() || "\"'`;\\$".contains(c)) {
        return Err("contains unsupported characters");
    }
    let base = match prefix {
        _ if value.starts_with('/') => "",
        Some(prefix) => prefix,
        None => return Err("must be absolute"),
    };
    let mut path = base.to_owned();
    for component in value.split('/').filter(|part| !part.is_empty()) {
        if matches!(component, "." | "..") {
            return Err("must not contain . or .. components");
        }
        path.push('/');
        path.push_str(component);
    }
    Ok(path)
}

#[test]
fn install_paths_are_absolute_normal_and_safe_to_quote() {
    for (value, expected) in [
        ("/usr", "/usr"),
        ("//opt//howdy next/", "/opt/howdy next"),
        ("/", ""),
        ("/nix/store/a-b_c.d+e=f", "/nix/store/a-b_c.d+e=f"),
    ] {
        assert_eq!(resolve(None, value).as_deref(), Ok(expected));
        assert_eq!(resolve(Some("/opt"), value).as_deref(), Ok(expected));
    }
    assert_eq!(
        resolve(Some("/usr"), "lib//a/").as_deref(),
        Ok("/usr/lib/a")
    );
    assert_eq!(resolve(Some(""), "lib").as_deref(), Ok("/lib"));
    for value in ["../etc", "lib/..", "./lib"] {
        assert!(resolve(Some("/usr"), value).is_err(), "{value:?}");
    }
    for value in [
        "",
        "usr",
        "./usr",
        "/usr/..",
        "/usr/./lib",
        "/a\"b",
        "/a'b",
        "/a;b",
        "/a\\b",
        "/a$b",
        "/a`b",
        "/a\nb",
        "/a\rb",
        "/a\0b",
    ] {
        assert!(resolve(None, value).is_err(), "{value:?}");
    }
}
