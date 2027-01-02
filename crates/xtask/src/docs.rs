//! The packaged `config.toml`, the manual pages and the shell completions. Settings, commands
//! and options come from the code; crates/cli/man holds only the prose around them.

use crate::{Result, args, path as installed};
use clap::{Arg, Command, CommandFactory};
use clap_complete::Shell;
use howdy_next_config::{reference, template};
use howdy_next_files::{AUTH_HELPER, ConfigFile, USER_MODELS_DIR};
use std::{fmt::Write, fs, path::Path};

pub const PAGES: [(&str, &str); 3] = [
    (
        "howdy-next.1",
        include_str!("../../cli/man/howdy-next.1.in"),
    ),
    (
        "howdy-next.toml.5",
        include_str!("../../cli/man/howdy-next.toml.5.in"),
    ),
    (
        "pam_howdy_next.8",
        include_str!("../../cli/man/pam_howdy_next.8.in"),
    ),
];

pub fn generate(directory: &Path, date: &str) -> Result<()> {
    fs::write(directory.join("config.toml"), template())?;
    for (name, page) in PAGES {
        fs::write(directory.join(name), render(page, date))?;
    }
    for shell in [Shell::Bash, Shell::Zsh, Shell::Fish] {
        let mut file = fs::File::create(directory.join(format!("completion.{shell}")))?;
        args::completions(shell, &mut file)?;
    }
    Ok(())
}

fn render(page: &str, date: &str) -> String {
    let (commands, options) = command_line();
    let path = |path: &str| format!("\"{}\"", escape(path));
    let helper = AUTH_HELPER.to_str().expect("install paths are UTF-8");
    let config_dir = ConfigFile::PATH.trim_end_matches("/config.toml");
    [
        ("@DATE@", date.to_owned()),
        ("@VERSION@", env!("CARGO_PKG_VERSION").to_owned()),
        ("@CONFIG_DIR@", path(config_dir)),
        ("@CONFIG_PATH@", path(ConfigFile::PATH)),
        ("@MODELS_DIR@", path(installed("modelsdir"))),
        ("@USER_MODELS_DIR@", path(USER_MODELS_DIR)),
        ("@AUTH_HELPER@", path(helper)),
        ("@PAM_DIR@", path(installed("pamdir"))),
        ("@COMMANDS@\n", commands),
        ("@OPTIONS@\n", options),
        ("@SETTINGS@\n", settings()),
    ]
    .iter()
    .fold(page.to_owned(), |page, (name, value)| {
        page.replace(name, value)
    })
}

/// The commands with their arguments, and each distinct option once.
fn command_line() -> (String, String) {
    let mut cli = args::Cli::command();
    cli.build();
    let mut commands = String::new();
    let mut options: Vec<String> = cli.get_arguments().map(option).collect();
    for command in cli
        .get_subcommands()
        .filter(|command| !command.is_hide_set())
    {
        // `help` repeats every command as its own subcommand.
        let arguments = command
            .get_arguments()
            .filter(|arg| !matches!(arg.get_id().as_str(), "help" | "version"));
        let mut label = command.get_name().to_owned();
        let mut notes = String::new();
        for arg in arguments {
            label.push(' ');
            label.push_str(&synopsis(arg));
            if !arg.is_positional() {
                let entry = option(arg);
                if !options.contains(&entry) {
                    options.push(entry);
                }
                continue;
            }
            let values: Vec<_> = arg
                .get_possible_values()
                .iter()
                .map(|value| value.get_name().to_owned())
                .collect();
            let note = if values.is_empty() {
                sentence(arg.get_help())
            } else {
                format!("{}.", values.join(", "))
            };
            notes.push_str(&line(&format!("{}: {note}", value_name(arg))));
        }
        commands.push_str(&entry(&label, &summary(command)));
        commands.push_str(&notes);
    }
    (commands, options.concat())
}

fn summary(command: &Command) -> String {
    sentence(command.get_about())
}

/// Clap drops the final period of a doc comment.
fn sentence(text: Option<&clap::builder::StyledStr>) -> String {
    let text = text
        .expect("every command and argument has help")
        .to_string();
    format!("{}.", text.trim_end_matches('.'))
}

fn value_name(arg: &Arg) -> String {
    let names = arg.get_value_names().unwrap_or_default();
    names.join(" ").to_uppercase()
}

fn synopsis(arg: &Arg) -> String {
    let text = if arg.is_positional() {
        value_name(arg)
    } else {
        let name = arg.get_short().map_or_else(
            || format!("--{}", arg.get_long().unwrap_or_default()),
            |short| format!("-{short}"),
        );
        format!("{name} {}", value(arg)).trim_end().to_owned()
    };
    if arg.is_required_set() {
        text
    } else {
        format!("[{text}]")
    }
}

/// Empty for a flag.
fn value(arg: &Arg) -> String {
    if arg.get_action().takes_values() {
        value_name(arg)
    } else {
        String::new()
    }
}

fn option(arg: &Arg) -> String {
    let names: Vec<_> = arg
        .get_short()
        .map(|short| format!("-{short}"))
        .into_iter()
        .chain(arg.get_long().map(|long| format!("--{long}")))
        .collect();
    let label = format!("{} {}", names.join(", "), value(arg));
    entry(label.trim_end(), &sentence(arg.get_help()))
}

fn settings() -> String {
    let mut text = String::new();
    let mut section = "";
    for setting in reference() {
        if setting.section != section {
            section = setting.section;
            let _ = writeln!(text, ".SS [{}]", escape(section));
        }
        text.push_str(&entry(setting.key, setting.description));
        text.push_str(&line(&setting.rule));
    }
    text
}

/// `\&` keeps a leading period or quote from starting a roff request.
fn entry(label: &str, text: &str) -> String {
    format!(".TP\n\\&\\fB{}\\fR\n\\&{}\n", escape(label), escape(text))
}

fn line(text: &str) -> String {
    format!(".br\n\\&{}\n", escape(text))
}

fn escape(text: &str) -> String {
    text.replace('\\', "\\e").replace('-', "\\-")
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        io::{ErrorKind, Write as _},
        process::{Command as Process, Stdio},
    };

    fn page(name: &str) -> String {
        let (_, page) = PAGES.iter().find(|(page, _)| *page == name).unwrap();
        render(page, "2026-01-02")
    }

    #[test]
    fn every_command_and_option_is_documented() {
        let page = page("howdy-next.1");
        for text in [
            ".TH HOWDY-NEXT 1 \"2026-01-02\" \"Howdy Next ",
            "\\fBadd [\\-U USER] [\\-y] [LABEL]\\fR\n\\&Capture one face",
            "\n.br\n\\&LABEL: Label to use instead of prompting (automatic with \\-y).\n",
            "\\fBremove [\\-U USER] [\\-y] ID\\fR",
            "\\&SHELL: bash, elvish, fish, powershell, zsh.\n",
            "\\fB\\-h, \\-\\-help\\fR",
            "\\fB\\-V, \\-\\-version\\fR",
            "\\fB\\-\\-snapshot FILE\\fR",
        ] {
            assert!(page.contains(text), "{text}\n{page}");
        }
        assert_eq!(page.matches("\\fB\\-y, \\-\\-yes\\fR").count(), 1);
        assert_eq!(
            page.contains("\\fB\\-\\-headless\\fR"),
            cfg!(feature = "gui")
        );
        assert!(!page.contains("renderer"));
    }

    #[test]
    fn installed_paths_are_documented() {
        let config_dir = ConfigFile::PATH.trim_end_matches("/config.toml");
        for (name, paths) in [
            (
                "howdy-next.1",
                &[ConfigFile::PATH, installed("modelsdir"), USER_MODELS_DIR][..],
            ),
            ("howdy-next.toml.5", &[ConfigFile::PATH]),
            (
                "pam_howdy_next.8",
                &[
                    config_dir,
                    ConfigFile::PATH,
                    USER_MODELS_DIR,
                    installed("pamdir"),
                    AUTH_HELPER.to_str().unwrap(),
                ],
            ),
        ] {
            let page = page(name);
            for path in paths {
                assert!(
                    page.contains(&format!("\"{}\"", escape(path))),
                    "{name}: {path}"
                );
            }
        }
    }

    #[test]
    fn every_setting_is_documented_under_its_section() {
        let page = page("howdy-next.toml.5");
        let mut rest = page.as_str();
        for setting in reference() {
            let heading = format!(".SS [{}]\n", setting.section);
            assert_eq!(page.matches(&heading).count(), 1);
            let entry = format!("\\fB{}\\fR\n", setting.key);
            let (before, after) = rest.split_once(&entry).unwrap();
            let start = page.len() - after.len();
            assert!(
                page[..start].rfind(".SS ") == page.find(&heading),
                "{before}"
            );
            assert!(after.contains(&line(&setting.rule)));
            rest = after;
        }
        assert!(page.contains("Prefer an infrared camera and its name in /dev/v4l/by\\-path."));
    }

    #[test]
    fn pages_are_complete_and_valid() {
        for (name, _) in PAGES {
            let page = page(name);
            assert!(!page.contains('@'), "{name}");
            let mandoc = Process::new("mandoc")
                .args(["-T", "lint", "-W", "warning"])
                .stdin(Stdio::piped())
                .stdout(Stdio::piped())
                .spawn();
            let mut mandoc = match mandoc {
                Ok(mandoc) => mandoc,
                Err(error) if error.kind() == ErrorKind::NotFound => {
                    eprintln!("skipped: mandoc is not installed");
                    return;
                }
                Err(error) => panic!("{error}"),
            };
            let mut stdin = mandoc.stdin.take().unwrap();
            stdin.write_all(page.as_bytes()).unwrap();
            drop(stdin);
            let output = mandoc.wait_with_output().unwrap();
            let text = String::from_utf8_lossy(&output.stdout);
            assert!(output.status.success(), "{name}: {text}");
        }
    }
}
