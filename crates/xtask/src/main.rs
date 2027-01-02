//! Build, install and uninstall Howdy Next. See README.md.
#![forbid(unsafe_code)]

#[path = "../../cli/src/args.rs"]
#[allow(
    dead_code,
    reason = "only the definitions are needed, and Rust 1.95 does not warn"
)]
mod args;
#[path = "../../vision/src/assets.rs"]
#[expect(dead_code, reason = "only the model names are needed")]
mod assets;
mod dist;
mod docs;
mod install;

use assets::{MOBILEFACENET, YUNET};
use clap::Parser;
use howdy_next_files::LAYOUT;
use std::{env, error::Error, path::PathBuf, process::ExitCode};

type Result<T, E = Box<dyn Error>> = std::result::Result<T, E>;

const MODELS: [&str; 2] = [YUNET.0, MOBILEFACENET.0];
const LANGUAGES: [&str; 3] = ["ru", "th", "vi"];
const PROGRAMS: [&str; 4] = [
    "howdy-next",
    "howdy-next-compare",
    "howdy-next-auth-helper",
    "libpam_howdy_next.so",
];
const LICENSES: [&str; 4] = [
    "LICENSE",
    "THIRD_PARTY_NOTICES.md",
    "third_party/licenses/YUNET-MIT.txt",
    "third_party/licenses/MOBILEFACENET-APACHE-2.0.txt",
];
/// Lets PAM modules in polkit's sandboxed helper use a camera.
const POLKIT: &str = "10-howdy-next.conf";
/// Written last, so that an interrupted `dist` cannot be installed.
const COMPLETE: &str = "complete";

#[derive(Debug, Parser)]
#[command(about)]
enum Command {
    /// Build everything as a normal user and collect it in target/dist.
    Dist(dist::Options),
    /// Copy target/dist into the system or DESTDIR. Run target/dist/xtask, not Cargo, as root.
    Install {
        /// Leave out the setuid bit, for a distribution that provides a setuid wrapper.
        #[arg(long)]
        no_setuid: bool,
    },
    /// Remove the installed files. Keep the configuration and the enrollments.
    Uninstall,
    /// `dist` runs this in the xtask that has the final install paths.
    #[command(hide = true)]
    Generate { directory: PathBuf, date: String },
}

/// One installed file: its name in target/dist, its destination and its mode.
struct File {
    source: String,
    destination: String,
    mode: u32,
}

/// Everything except the configuration, in the order of installation.
fn files(setuid: bool) -> Vec<File> {
    let mut files = Vec::new();
    let mut add = |source: &str, destination: String, mode| {
        files.push(File {
            source: source.to_owned(),
            destination,
            mode,
        });
    };
    for model in MODELS {
        add(model, format!("{}/{model}", path("modelsdir")), 0o644);
    }
    for language in LANGUAGES {
        let directory = format!("{}/{language}/LC_MESSAGES", path("localedir"));
        add(
            &format!("{language}.mo"),
            format!("{directory}/howdy-next.mo"),
            0o644,
        );
    }
    for (shell, destination) in [
        ("bash", "bash-completion/completions/howdy-next"),
        ("zsh", "zsh/site-functions/_howdy-next"),
        ("fish", "fish/vendor_completions.d/howdy-next.fish"),
    ] {
        let destination = format!("{}/{destination}", path("datadir"));
        add(&format!("completion.{shell}"), destination, 0o644);
    }
    for (page, _) in docs::PAGES {
        let section = page.rsplit('.').next().unwrap_or_default();
        add(
            page,
            format!("{}/man{section}/{page}", path("mandir")),
            0o644,
        );
    }
    for license in LICENSES {
        let name = file_name(license);
        add(name, format!("{}/{name}", path("licensedir")), 0o644);
    }
    add(POLKIT, format!("{}/{POLKIT}", polkit_directory()), 0o644);
    let [cli, compare, helper, module] = PROGRAMS;
    let private = format!("{}/howdy-next", path("libexecdir"));
    add(compare, format!("{private}/{compare}"), 0o755);
    // Setuid: a non-root PAM host, such as a screen locker, needs its own user's enrollment.
    let mode = if setuid { 0o4755 } else { 0o755 };
    add(helper, format!("{private}/{helper}"), mode);
    add(cli, format!("{}/{cli}", path("bindir")), 0o755);
    // Last: PAM must not load the module before the files it needs are there.
    add(
        module,
        format!("{}/{}", path("pamdir"), install::MODULE),
        0o755,
    );
    files
}

/// systemd reads this below /usr and /usr/local, whatever `libdir` is.
fn polkit_directory() -> String {
    let prefix = path("prefix");
    format!("{prefix}/lib/systemd/system/polkit-agent-helper@.service.d")
}

fn file_name(path: &str) -> &str {
    path.rsplit('/').next().unwrap_or(path)
}

/// An install path compiled into this program and the ones it installs.
fn path(name: &str) -> &'static str {
    let entry = LAYOUT.iter().find(|(entry, _)| *entry == name);
    entry.expect("crates/files/build.rs defines the path").1
}

fn main() -> ExitCode {
    match run(Command::parse()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("xtask: {error}");
            ExitCode::FAILURE
        }
    }
}

fn run(command: Command) -> Result<()> {
    let staging = || match env::var("DESTDIR") {
        Err(env::VarError::NotUnicode(_)) => Err("DESTDIR must be UTF-8"),
        value => Ok(value.unwrap_or_default()),
    };
    match command {
        Command::Dist(options) => dist::run(&options),
        Command::Generate { directory, date } => docs::generate(&directory, &date),
        Command::Install { no_setuid } => {
            let program = env::current_exe()?;
            let source = program.parent().ok_or("cannot locate target/dist")?;
            install::install(source, &staging()?, &files(!no_setuid))
        }
        Command::Uninstall => install::uninstall(&staging()?, &files(true)),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{collections::BTreeSet, fs};

    #[test]
    fn every_catalog_is_installed() {
        let directory = concat!(env!("CARGO_MANIFEST_DIR"), "/../pam/po");
        let catalogs: BTreeSet<_> = fs::read_dir(directory)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().into_string().unwrap())
            .filter_map(|name| name.strip_suffix(".po").map(str::to_owned))
            .collect();
        assert!(catalogs.iter().eq(LANGUAGES));
    }

    #[test]
    fn installing_cannot_change_the_built_paths() {
        for args in [
            "install prefix=/opt",
            "uninstall prefix=/opt",
            "install --prefix=/opt",
        ] {
            let args = std::iter::once("xtask").chain(args.split(' '));
            assert!(Command::try_parse_from(args).is_err());
        }
    }

    #[test]
    fn files_go_where_the_programs_look() {
        let files = files(true);
        let find = |source: &str| files.iter().find(|file| file.source == source).unwrap();
        let helper = find("howdy-next-auth-helper");
        assert_eq!(
            Ok(helper.destination.as_str()),
            howdy_next_files::AUTH_HELPER.to_str()
        );
        assert_eq!(helper.mode, 0o4755);
        assert_eq!(
            Ok(find("howdy-next-compare").destination.as_str()),
            howdy_next_files::COMPARE.to_str()
        );
        assert!(
            files
                .iter()
                .all(|file| file.mode & 0o4000 == 0 || file.source == helper.source)
        );
        assert!(
            super::files(false)
                .iter()
                .all(|file| file.mode & 0o4000 == 0)
        );
        assert!(files.last().unwrap().destination.ends_with(install::MODULE));
        let destinations: BTreeSet<_> = files.iter().map(|file| &file.destination).collect();
        assert_eq!(destinations.len(), files.len());
    }
}
