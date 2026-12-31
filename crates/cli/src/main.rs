#![deny(unsafe_code)]

mod add;
mod args;
mod diagnostics;
mod identity;
#[cfg(feature = "gui")]
mod overlay;
#[cfg(feature = "gui")]
mod preview;
mod snapshot;
#[cfg(feature = "gui")]
mod window;

use args::{Cli, Target};
use clap::Parser;
use howdy_next_camera::Camera;
use howdy_next_config::{Config, DevicePath, Rotate};
use howdy_next_files::{ConfigFile, UserName};
use howdy_next_storage::Store;
use nix::unistd::{Uid, getresgid, getresuid};
use std::{
    io::{self, BufRead, Write},
    process::ExitCode,
};

type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

fn main() -> ExitCode {
    match run(Cli::parse()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            let _ = diagnostic(io::stderr().lock(), error.as_ref());
            ExitCode::FAILURE
        }
    }
}

fn diagnostic(mut err: impl Write, error: &dyn std::error::Error) -> io::Result<()> {
    write!(err, "howdy-next: ")?;
    // TOML errors include the rejected source line, including any terminal controls.
    for line in error.to_string().lines() {
        writeln!(err, "{}", line.escape_debug())?;
    }
    Ok(())
}

fn committed(mut out: impl Write, mut err: impl Write, message: &str) {
    // A reporting error must not encourage retrying an already committed mutation.
    if let Err(error) = writeln!(out, "{message}").and_then(|()| out.flush()) {
        let _ = writeln!(err, "howdy-next: change committed; output failed: {error}");
    }
}

fn config() -> Result<Config> {
    load_config(ConfigFile::open, ConfigFile::read)
}

fn load_config<F>(
    open: impl FnOnce() -> io::Result<F>,
    read: impl FnOnce(&F) -> io::Result<Vec<u8>>,
) -> Result<Config> {
    let file = open().map_err(|error| {
        io::Error::new(
            error.kind(),
            format!("cannot open configuration ({}): {error}", ConfigFile::PATH),
        )
    })?;
    let bytes = read(&file).map_err(|error| {
        io::Error::new(
            error.kind(),
            format!("cannot read configuration ({}): {error}", ConfigFile::PATH),
        )
    })?;
    Ok(Config::parse(&bytes)?)
}

fn open_camera(device: &DevicePath, rotate: Rotate, warn_no_device: bool) -> io::Result<Camera> {
    Camera::open(device, rotate).map_err(|error| camera_error(device, warn_no_device, &error))
}

fn camera_error(device: &DevicePath, warn_no_device: bool, error: &io::Error) -> io::Error {
    let message = if warn_no_device && error.kind() == io::ErrorKind::NotFound {
        "configured camera not found; check video.device_path"
    } else {
        "cannot open camera"
    };
    io::Error::new(
        error.kind(),
        format!("{message} ({}): {error}", device.as_path().display()),
    )
}

fn run(command: Cli) -> Result<()> {
    let mut out = io::stdout().lock();
    match command {
        Cli::Completions { shell } => args::completions(shell, &mut out)?,
        #[cfg(feature = "gui")]
        Cli::Renderer { uid, gid } => return preview::render(uid, gid),
        Cli::Test(options) => {
            require_root()?;
            return diagnostics::run(options, out);
        }
        Cli::Add { options, label } => {
            let (store, user, uid) = account(options.target)?;
            let id = add::enroll(&store, &user, uid, label, options.yes)?;
            committed(
                out,
                io::stderr().lock(),
                &format!("Added enrollment {id} for {:?}.", user.as_str()),
            );
            return Ok(());
        }
        Cli::List(target) => {
            let (store, user, _) = account(target)?;
            let entries = store
                .inspect(&user)?
                .map(|s| s.entries())
                .transpose()?
                .unwrap_or_default();
            list(&user, &entries, &mut out)?;
        }
        Cli::Clear(options) => {
            let (store, user, _) = account(options.target)?;
            return clear_with(
                &user,
                options.yes,
                || Ok(store.inspect(&user)?),
                confirm,
                |snapshot| Ok(store.clear(snapshot)?),
                out,
                io::stderr().lock(),
            );
        }
        Cli::Remove { options, id } => {
            let (store, user, _) = account(options.target)?;
            return remove_with(
                &user,
                id,
                options.yes,
                || Ok(store.inspect(&user)?),
                |snapshot| Ok(snapshot.entries()?),
                confirm,
                |snapshot, id| Ok(store.remove(snapshot, id)?),
                out,
                io::stderr().lock(),
            );
        }
    }
    out.flush()?;
    Ok(())
}

fn list(
    user: &UserName,
    entries: &[howdy_next_enrollment::Entry],
    out: &mut impl Write,
) -> io::Result<()> {
    if entries.is_empty() {
        return writeln!(out, "No enrollments for {:?}.", user.as_str());
    }
    writeln!(out, "ID\tCreated (Unix seconds)\tLabel")?;
    for entry in entries {
        writeln!(
            out,
            "{}\t{}\t{:?}",
            entry.id(),
            entry.unix_seconds(),
            entry.label()
        )?;
    }
    Ok(())
}

fn clear_with<S>(
    user: &UserName,
    yes: bool,
    inspect: impl FnOnce() -> Result<Option<S>>,
    ask: impl FnOnce(bool, &str) -> Result<()>,
    delete: impl FnOnce(&S) -> Result<()>,
    mut out: impl Write,
    err: impl Write,
) -> Result<()> {
    if let Some(snapshot) = inspect()? {
        ask(
            yes,
            &format!("Clear all enrollments for {:?}?", user.as_str()),
        )?;
        delete(&snapshot)?;
        committed(out, err, "Enrollments cleared.");
        return Ok(());
    }
    writeln!(out, "No enrollments for {:?}.", user.as_str())?;
    out.flush()?;
    Ok(())
}

#[expect(
    clippy::too_many_arguments,
    reason = "private seam keeps CLI orchestration directly testable without public storage hooks"
)]
fn remove_with<S>(
    user: &UserName,
    id: u32,
    yes: bool,
    inspect: impl FnOnce() -> Result<Option<S>>,
    read_entries: impl FnOnce(&S) -> Result<Vec<howdy_next_enrollment::Entry>>,
    ask: impl FnOnce(bool, &str) -> Result<()>,
    delete: impl FnOnce(&S, u32) -> Result<()>,
    out: impl Write,
    err: impl Write,
) -> Result<()> {
    let snapshot = inspect()?.ok_or("no enrollments for this account")?;
    let entries = read_entries(&snapshot)?;
    let entry = entries
        .iter()
        .find(|entry| entry.id() == id)
        .ok_or_else(|| format!("no enrollment with ID {id} for {:?}", user.as_str()))?;
    ask(
        yes,
        &format!(
            "Remove enrollment {id} ({:?}) for {:?}?",
            entry.label(),
            user.as_str()
        ),
    )?;
    delete(&snapshot, id)?;
    let message = if entries.len() == 1 {
        "Last enrollment removed. Face verification is disabled for this account.".to_owned()
    } else {
        format!("Removed enrollment {id}.")
    };
    committed(out, err, &message);
    Ok(())
}

fn require_root() -> Result<()> {
    check_root_session(getresuid()?, getresgid()?)
}

fn check_root_session(uid: nix::unistd::ResUid, gid: nix::unistd::ResGid) -> Result<()> {
    if !uid.real.is_root()
        || !uid.effective.is_root()
        || !uid.saved.is_root()
        || gid.real != gid.effective
        || gid.real != gid.saved
    {
        return Err("this command requires a root session; run with sudo".into());
    }
    Ok(())
}

fn account(target: Target) -> Result<(Store, UserName, Option<Uid>)> {
    require_root()?;
    let (user, uid) = identity::target(target.user)?;
    Ok((Store::installed()?, user, uid))
}

fn confirm(yes: bool, prompt: &str) -> Result<()> {
    confirm_with(yes, prompt, io::stdin().lock(), io::stderr().lock())
}

fn confirm_with(yes: bool, prompt: &str, input: impl BufRead, mut err: impl Write) -> Result<()> {
    if yes {
        return Ok(());
    }
    write!(err, "{prompt} [y/N] ")?;
    err.flush()?;
    if !affirmative(input)? {
        return Err("not confirmed; no changes made".into());
    }
    Ok(())
}

fn affirmative(input: impl BufRead) -> io::Result<bool> {
    let mut answer = Vec::new();
    input.take(3).read_until(b'\n', &mut answer)?;
    Ok(matches!(answer.as_slice(), b"y" | b"Y" | b"y\n" | b"Y\n"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use clap::{CommandFactory, error::ErrorKind};
    use clap_complete::Shell;

    #[test]
    fn missing_camera_hint_respects_the_configured_warning() {
        for path in ["/dev/video1", "/dev/v4l/by-id/camera"] {
            let device = path.parse().unwrap();
            for warn in [false, true] {
                for kind in [io::ErrorKind::NotFound, io::ErrorKind::PermissionDenied] {
                    let error = camera_error(&device, warn, &io::Error::new(kind, "cause"));
                    let text = error.to_string();
                    assert_eq!(error.kind(), kind);
                    assert!(text.contains(path) && text.contains("cause"));
                    assert_eq!(
                        text.contains("video.device_path"),
                        warn && kind == io::ErrorKind::NotFound
                    );
                }
            }
        }
    }

    #[test]
    fn diagnostics_escape_rejected_config_source() {
        let error = Config::parse(b"[video]\ndevice_path='\x1b[31mbad'\n").unwrap_err();
        let mut stderr = Vec::new();
        diagnostic(&mut stderr, &error).unwrap();
        assert!(!stderr.contains(&0x1b));
        assert!(
            String::from_utf8(stderr)
                .unwrap()
                .contains("line 2, column")
        );
    }

    #[test]
    fn failed_output_does_not_turn_a_commit_into_a_retry() {
        let mut stderr = Vec::new();
        committed(&mut [][..], &mut stderr, "committed");
        assert!(
            String::from_utf8(stderr)
                .unwrap()
                .contains("change committed; output failed")
        );
    }

    #[test]
    fn every_shell_uses_the_live_command_tree() {
        use clap::ValueEnum;
        for &shell in Shell::value_variants() {
            let mut buf = Vec::new();
            args::completions(shell, &mut buf).unwrap();
            let script = String::from_utf8(buf).unwrap();
            assert!(
                script.contains("howdy-next") && script.contains("snapshot"),
                "{shell}"
            );
            assert!(
                !script.contains("renderer"),
                "{shell} offers a hidden command"
            );
        }
    }

    #[test]
    fn bash_completes_options_accounts_and_files() {
        let mut script = Vec::new();
        args::completions(Shell::Bash, &mut script).unwrap();
        let mut script = String::from_utf8(script).unwrap();
        script.push_str(
            r#"
            complete_words() {
                COMP_WORDS=("$@") COMP_CWORD=$(($# - 1)) COMPREPLY=()
                _howdy__next howdy-next "${COMP_WORDS[COMP_CWORD]}" "${COMP_WORDS[COMP_CWORD-1]}"
                echo " ${COMPREPLY[*]} "
            }
            complete_words howdy-next ""
            complete_words howdy-next add ""
            for command in add list remove clear test; do
                complete_words howdy-next $command -U roo
                complete_words howdy-next $command --user roo
            done
            complete_words howdy-next test --snapshot /et
            "#,
        );
        let output = std::process::Command::new("bash")
            .args(["-c", &script])
            .output()
            .unwrap();
        let text = String::from_utf8(output.stdout).unwrap();
        let lines: Vec<_> = text.lines().collect();
        assert_eq!(lines.len(), 13, "{text}");
        assert!(lines[0].contains(" list ") && lines[1].contains(" --yes "));
        assert!(
            lines[2..12].iter().all(|line| line.contains(" root ")),
            "{text}"
        );
        assert!(lines[12].contains(" /etc "), "{text}");
    }

    #[test]
    fn list_shows_id_time_and_label() {
        let user: UserName = "alice".parse().unwrap();
        let mut out = Vec::new();
        list(&user, &[], &mut out).unwrap();
        assert_eq!(out, b"No enrollments for \"alice\".\n");
        out.clear();
        list(&user, &[enrolled(7, "desk"), enrolled(9, "a\"b")], &mut out).unwrap();
        assert_eq!(
            String::from_utf8(out).unwrap(),
            "ID\tCreated (Unix seconds)\tLabel\n7\t42\t\"desk\"\n9\t42\t\"a\\\"b\"\n"
        );
    }

    fn enrolled(id: u32, label: &str) -> howdy_next_enrollment::Entry {
        let face = howdy_next_vision::Embedding::normalize([1.; 128]).unwrap();
        howdy_next_enrollment::Entry::new(id, label.into(), 42, vec![face]).unwrap()
    }

    #[test]
    fn mutations_ask_first_and_say_what_changed() {
        let user: UserName = "alice".parse().unwrap();
        for (entries, expected) in [
            (
                vec![enrolled(7, "desk")],
                "Last enrollment removed. Face verification is disabled for this account.\n",
            ),
            (
                vec![enrolled(7, "desk"), enrolled(9, "ir")],
                "Removed enrollment 7.\n",
            ),
        ] {
            let (mut out, mut asked) = (Vec::new(), Vec::new());
            remove_with(
                &user,
                7,
                false,
                || Ok(Some(())),
                |()| Ok(entries),
                |yes, prompt| confirm_with(yes, prompt, b"y\n".as_slice(), &mut asked),
                |(), _| Ok(()),
                &mut out,
                io::sink(),
            )
            .unwrap();
            assert_eq!(String::from_utf8(out).unwrap(), expected);
            assert_eq!(
                asked,
                b"Remove enrollment 7 (\"desk\") for \"alice\"? [y/N] "
            );
        }
        let (mut out, mut asked) = (Vec::new(), Vec::new());
        clear_with(
            &user,
            false,
            || Ok(Some(())),
            |yes, prompt| confirm_with(yes, prompt, b"y\n".as_slice(), &mut asked),
            |()| Ok(()),
            &mut out,
            io::sink(),
        )
        .unwrap();
        assert_eq!(out, b"Enrollments cleared.\n");
        assert_eq!(asked, b"Clear all enrollments for \"alice\"? [y/N] ");
    }

    #[test]
    fn a_failed_deletion_is_not_reported_as_done() {
        let user: UserName = "alice".parse().unwrap();
        let mut out = Vec::new();
        let removed = remove_with(
            &user,
            7,
            true,
            || Ok(Some(())),
            |()| Ok(vec![enrolled(7, "desk")]),
            |_, _| Ok(()),
            |(), _| Err("stale".into()),
            &mut out,
            io::sink(),
        );
        assert_eq!(removed.unwrap_err().to_string(), "stale");
        let cleared = clear_with(
            &user,
            true,
            || Ok(Some(())),
            |_, _| Ok(()),
            |()| Err("stale".into()),
            &mut out,
            io::sink(),
        );
        assert_eq!(cleared.unwrap_err().to_string(), "stale");
        assert_eq!(out, b"");
    }

    #[test]
    fn command_contract_rejects_ambiguous_or_obsolete_input() {
        Cli::command().debug_assert();
        for args in [
            "list --user ../alice",
            "list -y",
            "clear -U alice -U bob",
            "remove",
            "remove -1",
            "remove 01",
            "remove +1",
            "remove 4294967296",
            "check-config",
            "list --plain",
            "config",
            "set",
            "disable",
            "download-models",
            "snapshot",
        ] {
            let err = Cli::try_parse_from(
                std::iter::once("howdy-next").chain(args.split_ascii_whitespace()),
            )
            .unwrap_err();
            assert_eq!(err.exit_code(), 2, "{args}");
        }
        for (flag, kind) in [
            ("--help", ErrorKind::DisplayHelp),
            ("--version", ErrorKind::DisplayVersion),
        ] {
            let error = Cli::try_parse_from(["howdy-next", flag]).unwrap_err();
            assert_eq!(error.kind(), kind);
            assert_eq!(error.exit_code(), 0);
        }
    }

    #[test]
    fn only_explicit_yes_bypasses_the_prompt() {
        for flag in [None, Some("-y"), Some("--yes")] {
            for action in ["clear", "remove"] {
                let args = ["howdy-next", action, "--user", "alice"]
                    .into_iter()
                    .chain((action == "remove").then_some("0"))
                    .chain(flag);
                let (Cli::Clear(options) | Cli::Remove { options, id: 0 }) =
                    Cli::try_parse_from(args).unwrap()
                else {
                    panic!()
                };
                assert_eq!(options.yes, flag.is_some());
                assert_eq!(options.target.user.unwrap().as_str(), "alice");
            }
        }
        for input in ["y", "Y\n", "y\nmore"] {
            assert!(affirmative(input.as_bytes()).unwrap());
        }
        for input in ["", "\n", "n", "yes", "y ", "y\0", " y", "no\ny\n"] {
            assert!(!affirmative(input.as_bytes()).unwrap());
        }
    }

    #[test]
    fn config_io_errors_include_operation_and_path_while_preserving_kind() {
        for kind in [io::ErrorKind::NotFound, io::ErrorKind::PermissionDenied] {
            let err = load_config(
                || Err::<(), _>(io::Error::new(kind, "cause")),
                |()| unreachable!(),
            )
            .unwrap_err();
            let io_err = err.downcast_ref::<io::Error>().unwrap();
            assert_eq!(io_err.kind(), kind);
            let text = io_err.to_string();
            assert!(text.contains("cannot open configuration") && text.contains(ConfigFile::PATH));
        }
        let err = load_config(
            || Ok(()),
            |()| Err(io::Error::new(io::ErrorKind::InvalidData, "too large")),
        )
        .unwrap_err();
        let io_err = err.downcast_ref::<io::Error>().unwrap();
        assert_eq!(io_err.kind(), io::ErrorKind::InvalidData);
        let text = io_err.to_string();
        assert!(text.contains("cannot read configuration") && text.contains(ConfigFile::PATH));

        // TOML parse errors retain their escaped line/column diagnostics untouched.
        let err = load_config(
            || Ok(()),
            |()| Ok(b"[video]\ndark_threshold = 'bad'\n".to_vec()),
        )
        .unwrap_err();
        assert!(err.to_string().contains("line 2, column"));
    }

    #[test]
    fn root_gate_fails_closed_for_non_root_or_mismatched_slots() {
        use nix::unistd::{Gid, ResGid, ResUid};
        let root_u = Uid::from_raw(0);
        let user_u = Uid::from_raw(1000);
        let g0 = Gid::from_raw(0);
        let g1 = Gid::from_raw(1000);
        let ok_u = ResUid {
            real: root_u,
            effective: root_u,
            saved: root_u,
        };
        let ok_g = ResGid {
            real: g0,
            effective: g0,
            saved: g0,
        };
        assert!(check_root_session(ok_u, ok_g).is_ok());
        for bad_u in [
            ResUid {
                real: user_u,
                ..ok_u
            },
            ResUid {
                effective: user_u,
                ..ok_u
            },
            ResUid {
                saved: user_u,
                ..ok_u
            },
        ] {
            assert!(check_root_session(bad_u, ok_g).is_err());
        }
        for bad_g in [
            ResGid {
                effective: g1,
                ..ok_g
            },
            ResGid { saved: g1, ..ok_g },
        ] {
            assert!(check_root_session(ok_u, bad_g).is_err());
        }
    }

    #[test]
    fn remove_never_deletes_without_a_confirmed_entry() {
        let user: UserName = "alice".parse().unwrap();
        let emb = howdy_next_vision::Embedding::normalize([1.; 128]).unwrap();
        let entry = howdy_next_enrollment::Entry::new(7, "desk".into(), 1, vec![emb]).unwrap();
        for (id, answer, entries, expected) in [
            (
                7,
                b"n\n".as_slice(),
                Ok(vec![entry.clone()]),
                "not confirmed",
            ),
            (7, b"", Ok(vec![entry.clone()]), "not confirmed"),
            (
                6,
                b"y\n",
                Ok(vec![entry.clone()]),
                "no enrollment with ID 6",
            ),
            (8, b"y\n", Ok(vec![entry]), "no enrollment with ID 8"),
            (7, b"y\n", Err("damaged".into()), "damaged"),
        ] {
            let error = remove_with(
                &user,
                id,
                false,
                || Ok(Some(())),
                |()| entries,
                |yes, prompt| confirm_with(yes, prompt, answer, io::sink()),
                |(), _| panic!("deleted without a confirmed entry"),
                io::sink(),
                io::sink(),
            )
            .unwrap_err();
            assert!(error.to_string().contains(expected));
        }
    }

    #[test]
    fn confirmation_orchestration_fails_closed_and_preserves_inspected_snapshot() {
        struct FailRead;
        impl io::Read for FailRead {
            fn read(&mut self, _: &mut [u8]) -> io::Result<usize> {
                Err(io::Error::other("stdin failed"))
            }
        }
        impl BufRead for FailRead {
            fn fill_buf(&mut self) -> io::Result<&[u8]> {
                Err(io::Error::other("stdin failed"))
            }
            fn consume(&mut self, _: usize) {}
        }

        let user: UserName = "alice".parse().unwrap();
        for decline in [b"n\n".as_slice(), b"".as_slice()] {
            let mut deleted = false;
            let err = clear_with(
                &user,
                false,
                || Ok(Some("snap-token-42")),
                |yes, prompt| confirm_with(yes, prompt, decline, io::sink()),
                |_| {
                    deleted = true;
                    Ok(())
                },
                io::sink(),
                io::sink(),
            )
            .unwrap_err();
            assert!(!deleted);
            assert!(err.to_string().contains("not confirmed"));
        }
        // Nothing to clear is a success, without a prompt.
        let mut out = Vec::new();
        clear_with(
            &user,
            false,
            || Ok(None::<()>),
            |_, _| panic!("asked about nothing"),
            |()| panic!("deleted nothing"),
            &mut out,
            io::sink(),
        )
        .unwrap();
        assert_eq!(out, b"No enrollments for \"alice\".\n");
        assert!(confirm_with(false, "Clear?", FailRead, io::sink()).is_err());
        assert!(confirm_with(true, "Clear?", FailRead, io::sink()).is_ok());

        let mut cleared_token = None;
        let mut out = Vec::new();
        clear_with(
            &user,
            true,
            || Ok(Some("snap-token-99")),
            |yes, prompt| confirm_with(yes, prompt, FailRead, io::sink()),
            |token| {
                cleared_token = Some(*token);
                Ok(())
            },
            &mut out,
            io::sink(),
        )
        .unwrap();
        assert_eq!(cleared_token, Some("snap-token-99"));

        let emb = howdy_next_vision::Embedding::normalize([1.; 128]).unwrap();
        let entry = howdy_next_enrollment::Entry::new(7, "desk".into(), 1, vec![emb]).unwrap();
        let mut removed = None;
        let mut out = Vec::new();
        remove_with(
            &user,
            7,
            false,
            || Ok(Some("snap-remove-7")),
            |_| Ok(vec![entry]),
            |yes, prompt| confirm_with(yes, prompt, b"y\n".as_slice(), io::sink()),
            |token, id| {
                removed = Some((*token, id));
                Ok(())
            },
            &mut out,
            io::sink(),
        )
        .unwrap();
        assert_eq!(removed, Some(("snap-remove-7", 7)));
        assert!(
            String::from_utf8(out)
                .unwrap()
                .contains("Face verification is disabled")
        );
    }
}
