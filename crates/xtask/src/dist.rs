//! Build the programs and collect everything that `install` copies.

use crate::{COMPLETE, LANGUAGES, LICENSES, MODELS, POLKIT, PROGRAMS, Result, file_name};
use blake2::{Blake2b512, Digest};
use clap::Args;
use howdy_next_files::LAYOUT;
use std::{
    env,
    ffi::OsString,
    fmt::Write,
    fs,
    path::{Path, PathBuf},
    process::Command,
};

const NOTICES: &str = include_str!("../../../THIRD_PARTY_NOTICES.md");
/// The target of this program, which can run here.
const HOST: &str = env!("XTASK_TARGET");

#[derive(Debug, Args)]
pub struct Options {
    /// Directory with the pinned ONNX models. By default, curl downloads them to target/models.
    #[arg(long, value_name = "DIRECTORY")]
    models: Option<PathBuf>,
    /// Build the programs for this target triple. The default is `CARGO_BUILD_TARGET`,
    /// then the target of xtask itself.
    #[arg(long, value_name = "TRIPLE")]
    target: Option<String>,
    /// Install paths, such as prefix=/usr libexecdir=lib. Relative ones are below the prefix.
    /// crates/files/build.rs lists the names and the defaults.
    #[arg(value_name = "NAME=VALUE", value_parser = setting)]
    paths: Vec<(String, String)>,
}

fn setting(text: &str) -> Result<(String, String), String> {
    let names = || LAYOUT.map(|(name, _)| name).join(", ");
    let (name, value) = text.split_once('=').ok_or("expected NAME=VALUE")?;
    if !LAYOUT.iter().any(|(known, _)| *known == name) {
        return Err(format!("expected one of: {}", names()));
    }
    // Usually an unset shell variable. The build would silently use the default path.
    if value.is_empty() {
        return Err("expected a value".into());
    }
    Ok((format!("HOWDY_NEXT_INSTALL_{name}"), value.to_owned()))
}

pub fn run(options: &Options) -> Result<()> {
    let root = Path::new(env!("CARGO_MANIFEST_DIR"))
        .ancestors()
        .nth(2)
        .ok_or("cannot locate the workspace")?;
    let target = env::var_os("CARGO_TARGET_DIR").map_or_else(|| root.join("target"), Into::into);
    let target = std::path::absolute(target)?;
    let dist = target.join("dist");
    match fs::remove_dir_all(&dist) {
        Err(error) if error.kind() != std::io::ErrorKind::NotFound => return Err(error.into()),
        _ => fs::create_dir_all(&dist)?,
    }
    for name in MODELS {
        let directory = options
            .models
            .clone()
            .unwrap_or_else(|| target.join("models"));
        let path = directory.join(name);
        if options.models.is_none() && !fs::read(&path).is_ok_and(|old| verify(name, &old).is_ok())
        {
            fs::create_dir_all(&directory)?;
            download(name, &path)?;
        }
        fs::write(dist.join(name), pinned(name, &path)?)?;
    }

    // Always name the target: `build.target` in a Cargo config would move the output elsewhere.
    let build = |packages: &[&str], triple: &str| {
        let mut cargo =
            Command::new(env::var_os("CARGO").unwrap_or_else(|| OsString::from("cargo")));
        cargo
            .current_dir(root)
            .args(["build", "--release", "--locked"])
            .args(packages)
            .arg(format!("--target={triple}"))
            .env("CARGO_TARGET_DIR", &target)
            .env_remove("CARGO_BUILD_TARGET")
            .envs(options.paths.iter().map(|(name, value)| (name, value)));
        if !cfg!(feature = "gui") {
            cargo.arg("--no-default-features");
        }
        execute(&mut cargo)
    };
    let triple = options
        .target
        .clone()
        .or_else(|| env::var("CARGO_BUILD_TARGET").ok());
    let triple = triple.as_deref().unwrap_or(HOST);
    build(&["--workspace", "--exclude=xtask"], triple)?;
    // This process has the default install paths. Build the xtask that has the requested ones.
    build(&["--package=xtask"], HOST)?;

    let programs = target.join(triple).join("release");
    for program in PROGRAMS {
        copy(&programs.join(program), &dist)?;
    }
    copy(&target.join(HOST).join("release/xtask"), &dist)?;
    for license in LICENSES {
        copy(&root.join(license), &dist)?;
    }
    copy(&root.join("crates/xtask").join(POLKIT), &dist)?;
    for language in LANGUAGES {
        execute(
            Command::new("msgfmt")
                .args(["--check", "-o"])
                .arg(dist.join(format!("{language}.mo")))
                .arg(root.join(format!("crates/pam/po/{language}.po"))),
        )?;
    }
    execute(
        Command::new(dist.join("xtask"))
            .arg("generate")
            .arg(&dist)
            .arg(date()?),
    )?;
    fs::write(dist.join(COMPLETE), "")?;
    println!("Ready to install: sudo {}/xtask install", dist.display());
    Ok(())
}

/// `THIRD_PARTY_NOTICES.md` records the digest and the link below the name of each model.
fn notice(name: &str, before: &str, after: char) -> Result<&'static str, String> {
    NOTICES
        .split_once(&format!("- File: `{name}`"))
        .and_then(|(_, rest)| rest.split_once(before))
        .and_then(|(_, rest)| rest.split_once(after))
        .map(|(value, _)| value)
        .ok_or_else(|| format!("THIRD_PARTY_NOTICES.md has no {before:?} for {name}"))
}

fn download(name: &str, path: &Path) -> Result<()> {
    println!("Downloading {name}");
    execute(
        Command::new("curl")
            .args(["--fail", "--location", "--silent", "--show-error"])
            .args(["--proto", "=https", "--output"])
            .arg(path)
            .arg(notice(name, "[direct download](", ')')?),
    )
}

fn pinned(name: &str, path: &Path) -> Result<Vec<u8>> {
    let model = fs::read(path).map_err(|error| format!("{}: {error}", path.display()))?;
    verify(name, &model)?;
    Ok(model)
}

fn verify(name: &str, model: &[u8]) -> Result<(), String> {
    let pinned = notice(name, "BLAKE2b: `", '`')?;
    let digest = Blake2b512::digest(model)
        .iter()
        .fold(String::new(), |mut text, byte| {
            let _ = write!(text, "{byte:02x}");
            text
        });
    if digest == pinned {
        Ok(())
    } else {
        Err(format!("{name} is not the pinned model"))
    }
}

/// The date of the manual pages, reproducible with `SOURCE_DATE_EPOCH`.
fn date() -> Result<String> {
    let when =
        env::var("SOURCE_DATE_EPOCH").map_or_else(|_| "now".into(), |time| format!("@{time}"));
    let output = Command::new("date")
        .args(["--utc", "--date", &when, "+%F"])
        .output()?;
    if !output.status.success() {
        return Err("SOURCE_DATE_EPOCH must be a Unix timestamp".into());
    }
    Ok(String::from_utf8(output.stdout)?.trim().to_owned())
}

fn copy(source: &Path, directory: &Path) -> Result<()> {
    let name = source
        .to_str()
        .map(file_name)
        .ok_or("paths must be UTF-8")?;
    fs::copy(source, directory.join(name))
        .map_err(|error| format!("{}: {error}", source.display()))?;
    Ok(())
}

fn execute(command: &mut Command) -> Result<()> {
    let name = command.get_program().display().to_string();
    let status = command
        .status()
        .map_err(|error| format!("{name}: {error}"))?;
    if status.success() {
        Ok(())
    } else {
        Err(format!("{name} failed ({status})").into())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_pinned_models_are_accepted() {
        let file = tempfile::NamedTempFile::new().unwrap();
        fs::write(file.path(), b"other").unwrap();
        for name in MODELS {
            let error = pinned(name, file.path()).unwrap_err().to_string();
            assert!(error.contains("not the pinned"), "{error}");
        }
        assert!(verify("other.onnx", b"").unwrap_err().contains("has no"));
    }

    #[test]
    fn every_model_has_its_own_download() {
        for name in MODELS {
            let link = notice(name, "[direct download](", ')').unwrap();
            assert!(
                link.starts_with("https://") && link.ends_with(name),
                "{link}"
            );
        }
    }

    #[test]
    fn only_known_install_paths_are_accepted() {
        assert_eq!(
            setting("libexecdir=lib"),
            Ok(("HOWDY_NEXT_INSTALL_libexecdir".into(), "lib".into()))
        );
        for text in ["prefix", "Prefix=/usr", "=/usr", "libexec=lib", "prefix="] {
            assert!(setting(text).is_err(), "{text}");
        }
    }
}
