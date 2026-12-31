//! The setuid helper: give an unprivileged PAM host the files of its own account, and nothing else.
//!
//! It checks the caller's account and the socket on descriptor 3 before it opens any runtime file.

use std::{
    env,
    ffi::{CStr, CString, OsStr, OsString},
    io::{self, Write},
    os::{
        fd::{FromRawFd as _, OwnedFd, RawFd},
        unix::ffi::OsStrExt as _,
    },
    process::ExitCode,
};

use howdy_next_files::UserName;
use howdy_next_runtime::{HelperChannel, OPEN_COMMAND, SOCKET_FD};
use nix::{
    libc,
    unistd::{Uid, User},
};

const WRONG_USER: &str = "howdy-next-auth-helper can only open runtime files for the calling user";
const INVALID_NAME: &str = "Invalid user name. Refusing to use an unsafe model file path.";

#[derive(Debug, PartialEq)]
enum Request {
    Usage(ExitCode),
    Open(OsString),
}

fn request(mut args: impl Iterator<Item = OsString>) -> Request {
    match (args.next(), args.next(), args.next()) {
        (Some(option), None, None) if option == "--help" || option == "-h" => {
            Request::Usage(ExitCode::SUCCESS)
        }
        (Some(command), Some(name), None) if command.as_bytes() == OPEN_COMMAND.to_bytes() => {
            Request::Open(name)
        }
        _ => Request::Usage(ExitCode::FAILURE),
    }
}

fn validate(name: &OsStr, effective: Uid, real: Uid) -> Result<UserName, &'static str> {
    if !effective.is_root() {
        return Err("howdy-next-auth-helper must be installed setuid root");
    }
    // nix decodes passwd names lossily; U+FFFD cannot prove an exact byte match.
    let name = name
        .to_str()
        .filter(|name| !name.contains(char::REPLACEMENT_CHARACTER))
        .ok_or(INVALID_NAME)?;
    let user = name.parse().map_err(|_| INVALID_NAME)?;
    if real.as_raw() == u32::MAX || real.is_root() != (name == "root") {
        return Err(WRONG_USER);
    }
    Ok(user)
}

#[expect(unsafe_code, reason = "the inherited descriptor may be closed")]
fn pin(fd: RawFd) -> io::Result<OwnedFd> {
    // SAFETY: F_DUPFD_CLOEXEC takes an integer minimum and rejects invalid descriptors.
    let copy = unsafe { libc::fcntl(fd, libc::F_DUPFD_CLOEXEC, SOCKET_FD + 1) };
    if copy < 0 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: fcntl returned a fresh descriptor owned solely by this call.
    Ok(unsafe { OwnedFd::from_raw_fd(copy) })
}

fn caller_matches(
    user: &UserName,
    real: Uid,
    by_uid: impl FnOnce(Uid) -> nix::Result<Option<User>>,
    by_name: impl FnOnce(&str) -> nix::Result<Option<User>>,
) -> Result<(), String> {
    let exact = |key, result: nix::Result<Option<User>>| {
        let account = result
            .map_err(|e| format!("Failed to resolve calling user by {key}: {e}"))?
            .ok_or_else(|| format!("Failed to resolve calling user by {key}: no passwd entry"))?;
        if account.uid == real && account.name == user.as_str() {
            Ok(())
        } else {
            Err(WRONG_USER.to_owned())
        }
    };
    exact("UID", by_uid(real))?;
    exact("name", by_name(user.as_str()))
}

fn open(name: &OsStr, diagnostic: &mut dyn FnMut(&io::Error)) -> Result<(), String> {
    let real = Uid::current();
    let user = validate(name, Uid::effective(), real)?;
    // Pin before NSS can reuse a closed descriptor 3 for an unrelated open.
    let channel = pin(SOCKET_FD).and_then(HelperChannel::adopt).map_err(|e| {
        format!(
            "howdy-next-auth-helper requires an inherited descriptor socket on descriptor {SOCKET_FD}: {e}"
        )
    })?;
    caller_matches(&user, real, User::from_uid, User::from_name)?;
    channel
        .send_for(&user, diagnostic)
        .map_err(|e| e.to_string())
}

fn sanitized(text: &str) -> CString {
    CString::new(text.as_bytes().escape_ascii().to_string()).expect("escaped ASCII")
}

#[expect(
    unsafe_code,
    reason = "PAM redirects stderr; use authpriv with a fixed ident"
)]
fn syslog(message: &CStr) {
    // SAFETY: the retained ident is static and the sole %s argument is a live C string.
    unsafe {
        libc::openlog(
            c"howdy-next-auth-helper".as_ptr(),
            libc::LOG_PID,
            libc::LOG_AUTHPRIV,
        );
        libc::syslog(libc::LOG_WARNING, c"%s".as_ptr(), message.as_ptr());
        libc::closelog();
    }
}

fn run_open(
    operation: impl FnOnce(&mut dyn FnMut(&io::Error)) -> Result<(), String>,
    mut log: impl FnMut(&CStr),
    mut stderr: impl Write,
) -> ExitCode {
    // The caller learns only that storage is invalid. The cause goes to authpriv syslog.
    let result = operation(&mut |cause| {
        let line = sanitized(&cause.to_string());
        log(&line);
    });
    if let Err(error) = result {
        let failure = sanitized(&error);
        log(&failure);
        let _ = stderr.write_all(failure.as_bytes());
        let _ = stderr.write_all(b"\n");
        ExitCode::FAILURE
    } else {
        ExitCode::SUCCESS
    }
}

fn main() -> ExitCode {
    let name = match request(env::args_os().skip(1)) {
        Request::Usage(status) => {
            let usage = "Usage: howdy-next-auth-helper open <user>";
            if status == ExitCode::SUCCESS {
                let _ = writeln!(io::stdout(), "{usage}");
            } else {
                let _ = writeln!(io::stderr(), "{usage}");
            }
            return status;
        }
        Request::Open(name) => name,
    };
    run_open(|diagnostic| open(&name, diagnostic), syslog, io::stderr())
}

#[cfg(test)]
mod tests {
    use super::*;
    use nix::{errno::Errno, unistd::Gid};
    use std::path::PathBuf;

    const ROOT: Uid = Uid::from_raw(0);
    const ALICE: Uid = Uid::from_raw(1001);

    #[test]
    fn only_exact_commands_are_accepted() {
        let parse = |args: &[&str]| request(args.iter().map(OsString::from));
        for flag in ["-h", "--help"] {
            assert_eq!(parse(&[flag]), Request::Usage(ExitCode::SUCCESS));
        }
        assert_eq!(parse(&["open", "用户"]), Request::Open("用户".into()));
        for args in [
            [].as_slice(),
            &["open"],
            &["--help", "Alice"],
            &["read", "Alice"],
            &["open", "Alice", "extra"],
        ] {
            assert_eq!(parse(args), Request::Usage(ExitCode::FAILURE));
        }
    }

    #[test]
    fn requires_effective_root_and_an_unambiguous_name_and_uid() {
        for (name, real) in [("root", ROOT), ("Alice", ALICE), ("用户", ALICE)] {
            assert_eq!(validate(name.as_ref(), ROOT, real).unwrap().as_str(), name);
        }
        for (name, effective, real) in [
            ("Alice", ALICE, ALICE),
            ("root", ALICE, ROOT),
            ("Alice", ROOT, ROOT),
            ("root", ROOT, ALICE),
            ("Alice", ROOT, Uid::from_raw(u32::MAX)),
            ("", ROOT, ALICE),
            ("../Alice", ROOT, ALICE),
            ("-h", ROOT, ALICE),
            ("A\u{fffd}", ROOT, ALICE),
        ] {
            assert!(validate(name.as_ref(), effective, real).is_err());
        }
        assert!(validate(OsStr::from_bytes(b"A\xff"), ROOT, ALICE).is_err());
    }

    #[test]
    fn both_passwd_lookups_must_agree_exactly() {
        let user = "Alice".parse().unwrap();
        let record = |name: &str, uid| {
            Ok(Some(User {
                name: name.to_owned(),
                uid,
                gid: Gid::from_raw(1001),
                passwd: CString::default(),
                gecos: CString::default(),
                dir: PathBuf::default(),
                shell: PathBuf::default(),
            }))
        };
        let valid = record("Alice", ALICE);
        let matches = |numbered, named| caller_matches(&user, ALICE, |_| numbered, |_| named);
        assert_eq!(matches(valid.clone(), valid.clone()), Ok(()));
        for (invalid, cause) in [
            (Err(Errno::EIO), Errno::EIO.to_string()),
            (Ok(None), "no passwd entry".into()),
        ] {
            for (key, result) in [
                ("UID", matches(invalid.clone(), valid.clone())),
                ("name", matches(valid.clone(), invalid)),
            ] {
                assert_eq!(
                    result.unwrap_err(),
                    format!("Failed to resolve calling user by {key}: {cause}")
                );
            }
        }
        for invalid in [
            record("alice", ALICE),
            record("A\u{fffd}", ALICE),
            record("Alice", ROOT),
            record("Alice", Uid::from_raw(u32::MAX)),
        ] {
            assert_eq!(
                matches(invalid.clone(), valid.clone()).unwrap_err(),
                WRONG_USER
            );
            assert_eq!(matches(valid.clone(), invalid).unwrap_err(), WRONG_USER);
        }
    }

    #[test]
    fn enrollment_warning_stays_in_private_log_even_when_publication_fails() {
        let warning = r"hash: bad\n\x00\x1b%s\xe2\x80\xae";
        for (emit_warning, result) in [
            (true, Ok(())),
            (true, Err("send: failed\r")),
            (false, Err("config: failed")),
        ] {
            let logged = std::cell::RefCell::new(Vec::new());
            let mut stderr = Vec::new();
            let status = run_open(
                |diagnostic| {
                    if emit_warning {
                        diagnostic(&io::Error::other("hash: bad\n\0\x1b%s\u{202e}"));
                        assert_eq!(*logged.borrow(), [warning]);
                    }
                    result.map_err(str::to_owned)
                },
                |line| logged.borrow_mut().push(line.to_str().unwrap().to_owned()),
                &mut stderr,
            );
            match (emit_warning, result) {
                (true, Ok(())) => {
                    assert_eq!(status, ExitCode::SUCCESS);
                    assert_eq!(stderr, b"");
                }
                (true, Err(_)) => {
                    assert_eq!(status, ExitCode::FAILURE);
                    assert_eq!(logged.into_inner(), [warning, r"send: failed\r"]);
                    assert_eq!(stderr, b"send: failed\\r\n");
                }
                (false, Err(_)) => {
                    assert_eq!(status, ExitCode::FAILURE);
                    assert_eq!(logged.into_inner(), ["config: failed"]);
                    assert_eq!(stderr, b"config: failed\n");
                }
                (false, Ok(())) => unreachable!(),
            }
        }
    }

    #[test]
    fn invalid_descriptor_is_not_adopted() {
        assert_eq!(pin(-1).unwrap_err().raw_os_error(), Some(libc::EBADF));
    }
}
