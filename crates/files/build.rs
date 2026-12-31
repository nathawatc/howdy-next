//! The one source of install paths. `HOWDY_NEXT_INSTALL_<name>` overrides an entry; `cargo xtask
//! dist <name>=<value>` sets it and `xtask install` uses the paths compiled in here.
//! Installed programs never take a path from their environment.

#[path = "src/install_path.rs"]
mod install_path;

use std::{env, fs, path::Path};

/// Each default can refer to the entries before it.
const PATHS: [(&str, &str); 15] = [
    ("prefix", "/usr/local"),
    ("bindir", "{prefix}/bin"),
    ("libdir", "{prefix}/lib"),
    ("libexecdir", "{prefix}/libexec"),
    ("datadir", "{prefix}/share"),
    ("localedir", "{datadir}/locale"),
    ("mandir", "{datadir}/man"),
    ("licensedir", "{datadir}/licenses/howdy-next"),
    ("sysconfdir", "/etc"),
    ("localstatedir", "/var"),
    ("pamdir", "{libdir}/security"),
    ("configdir", "{sysconfdir}/howdy-next"),
    ("modelsdir", "{datadir}/howdy-next/models"),
    (
        "usermodelsdir",
        "{localstatedir}/lib/howdy-next/user-models",
    ),
    // Differs from the installed file where a wrapper provides setuid, as on NixOS.
    (
        "authhelper",
        "{libexecdir}/howdy-next/howdy-next-auth-helper",
    ),
];

fn prefix<'a>(paths: &'a [(&str, String)]) -> Option<&'a str> {
    paths.first().map(|(_, path)| path.as_str())
}

fn main() {
    let mut paths: Vec<(&str, String)> = Vec::new();
    for (name, default) in PATHS {
        let key = format!("HOWDY_NEXT_INSTALL_{name}");
        println!("cargo:rerun-if-env-changed={key}");
        let path = match env::var(&key) {
            Ok(value) if !value.is_empty() => install_path::resolve(prefix(&paths), &value)
                .and_then(|path| {
                    if path.is_empty() && name != "prefix" {
                        return Err("must not be the root directory");
                    }
                    Ok(path)
                })
                .unwrap_or_else(|error| panic!("install path {name}: {value:?} {error}")),
            Err(env::VarError::NotUnicode(_)) => panic!("install path {name}: must be UTF-8"),
            _ => paths
                .iter()
                .fold(default.to_owned(), |path, (base, value)| {
                    path.replace(&format!("{{{base}}}"), value)
                }),
        };
        println!("cargo:rustc-env={key}={path}");
        paths.push((name, path));
    }
    // The debug format is a Rust array expression, which `LAYOUT` includes.
    let out = env::var_os("OUT_DIR").expect("Cargo sets OUT_DIR");
    fs::write(Path::new(&out).join("layout.rs"), format!("{paths:?}")).expect("write layout.rs");
}
