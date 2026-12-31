//! Which account a command changes. Never guess: take an explicit account, or exactly one complete
//! sudo, doas or pkexec identity that passwd confirms in both directions. Never infer root.

use std::{
    env,
    ffi::{OsStr, OsString},
    io,
};

use howdy_next_files::UserName;
use nix::unistd::{Uid, User};

const WRAPPER_KEYS: [&str; 5] = [
    "SUDO_USER",
    "SUDO_UID",
    "SUDO_GID",
    "DOAS_USER",
    "PKEXEC_UID",
];

pub fn target(explicit: Option<UserName>) -> io::Result<(UserName, Option<Uid>)> {
    resolve(explicit, env::vars_os, User::from_name, User::from_uid)
}

// Unlike cleanup, capture requires a live, exact account. Only explicit --user root can select UID 0.
pub fn enrollment_uid(name: &UserName, expected: Option<Uid>) -> io::Result<Uid> {
    checked_uid(name, expected, User::from_name(name.as_str())?)
}

fn checked_uid(name: &UserName, expected: Option<Uid>, account: Option<User>) -> io::Result<Uid> {
    let current = active_uid(name, account)?;
    if expected.is_some_and(|uid| uid != current) {
        return Err(io::Error::other("account changed during enrollment"));
    }
    Ok(current)
}

fn active_uid(name: &UserName, account: Option<User>) -> io::Result<Uid> {
    let account = account.filter(|account| {
        account.name == name.as_str()
            && !account.name.contains('\u{fffd}')
            && account.uid.as_raw() != u32::MAX
            && account.uid.is_root() == (name.as_str() == "root")
    });
    account
        .map(|account| account.uid)
        .ok_or_else(|| io::Error::other("no exact active enrollment account"))
}

fn resolve<E: Iterator<Item = (OsString, OsString)>>(
    explicit: Option<UserName>,
    env: impl FnOnce() -> E,
    by_name: impl FnOnce(&str) -> nix::Result<Option<User>>,
    by_uid: impl FnOnce(Uid) -> nix::Result<Option<User>>,
) -> io::Result<(UserName, Option<Uid>)> {
    // Explicit targets need not exist in passwd (e.g. cleanup after account deletion).
    if let Some(name) = explicit {
        return Ok((name, None));
    }

    let mut values: [Option<OsString>; 5] = Default::default();
    for (key, value) in env() {
        // A duplicated key has no single trustworthy value, whichever one getenv would pick.
        if let Some(slot) = WRAPPER_KEYS.iter().position(|name| key == *name)
            && values[slot].replace(value).is_some()
        {
            return Err(unresolved());
        }
    }
    let (name, expected_uid) = match values.each_ref().map(Option::as_deref) {
        [Some(name), Some(uid), Some(gid), None, None] => {
            // SUDO_GID is the invoking group, not necessarily the passwd primary group (newgrp).
            parse_id(gid)?;
            (name, Some(parse_uid(uid)?))
        }
        [None, None, None, Some(name), None] => (name, None),
        [None, None, None, None, Some(uid)] => {
            let uid = parse_uid(uid)?;
            let account = by_uid(uid)?
                .filter(|account| account.uid == uid)
                .ok_or_else(unresolved)?;
            let name = implicit_name(&account.name)?;
            let reverse = by_name(name.as_str())?;
            return confirm(name, uid, reverse);
        }
        _ => return Err(unresolved()),
    };

    let name = implicit_name(name.to_str().ok_or_else(unresolved)?)?;
    let account = by_name(name.as_str())?.ok_or_else(unresolved)?;
    if account.name != name.as_str()
        || !usable_uid(account.uid)
        || expected_uid.is_some_and(|uid| uid != account.uid)
    {
        return Err(unresolved());
    }
    confirm(name, account.uid, by_uid(account.uid)?)
}

fn confirm(name: UserName, uid: Uid, reverse: Option<User>) -> io::Result<(UserName, Option<Uid>)> {
    if reverse.is_some_and(|account| account.name == name.as_str() && account.uid == uid) {
        Ok((name, Some(uid)))
    } else {
        Err(unresolved())
    }
}

fn parse_id(value: &OsStr) -> io::Result<u32> {
    let value = value.to_str().ok_or_else(unresolved)?;
    if !value.bytes().all(|byte| byte.is_ascii_digit()) {
        return Err(unresolved());
    }
    // Linux reserves the all-ones ID as a sentinel, not an account or group ID.
    value
        .parse()
        .ok()
        .filter(|&id| id != u32::MAX)
        .ok_or_else(unresolved)
}

fn parse_uid(value: &OsStr) -> io::Result<Uid> {
    let uid = Uid::from_raw(parse_id(value)?);
    if !usable_uid(uid) {
        return Err(unresolved());
    }
    Ok(uid)
}

const fn usable_uid(uid: Uid) -> bool {
    !uid.is_root() && uid.as_raw() != u32::MAX
}

fn implicit_name(name: &str) -> io::Result<UserName> {
    // nix decodes passwd names lossily; a replacement character cannot prove exact bytes.
    if name == "root" || name.contains('\u{fffd}') {
        return Err(unresolved());
    }
    name.parse().map_err(|_| unresolved())
}

fn unresolved() -> io::Error {
    io::Error::new(
        io::ErrorKind::InvalidInput,
        "cannot resolve an unambiguous non-root account; use --user",
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use nix::{errno::Errno, unistd::Gid};
    use std::{ffi::CString, os::unix::ffi::OsStrExt as _, path::PathBuf};

    const ALICE: Uid = Uid::from_raw(1001);
    const DOAS: &[(&str, &[u8])] = &[("DOAS_USER", b"Alice")];
    const PKEXEC: &[(&str, &[u8])] = &[("PKEXEC_UID", b"1001")];
    const SUDO: &[(&str, &[u8])] = &[
        ("SUDO_USER", b"Alice"),
        ("SUDO_UID", b"1001"),
        ("SUDO_GID", b"0"),
    ];

    fn passwd(name: &str, uid: Uid) -> User {
        User {
            name: name.to_owned(),
            passwd: CString::default(),
            uid,
            gid: Gid::from_raw(1001),
            gecos: CString::default(),
            dir: PathBuf::default(),
            shell: PathBuf::default(),
        }
    }

    fn env(entries: &[(&str, &[u8])]) -> impl FnOnce() -> std::vec::IntoIter<(OsString, OsString)> {
        let entries: Vec<_> = entries
            .iter()
            .map(|(name, value)| (OsString::from(name), OsStr::from_bytes(value).to_owned()))
            .collect();
        || entries.into_iter()
    }

    fn rejects_before_passwd(entries: &[(&str, &[u8])]) {
        let err = resolve(
            None,
            env(entries),
            |_| panic!("unexpected name lookup"),
            |_| panic!("unexpected UID lookup"),
        )
        .unwrap_err();
        assert_eq!(err.kind(), io::ErrorKind::InvalidInput, "{entries:?}");
    }

    #[test]
    fn enrollment_requires_an_exact_active_account_and_no_root_alias() {
        let alice = &"Alice".parse().unwrap();
        let root = &"root".parse().unwrap();
        assert_eq!(
            active_uid(alice, Some(passwd("Alice", ALICE))).unwrap(),
            ALICE
        );
        assert!(
            active_uid(root, Some(passwd("root", Uid::from_raw(0))))
                .unwrap()
                .is_root()
        );
        for account in [
            None,
            Some(passwd("alice", ALICE)),
            Some(passwd("Alice", Uid::from_raw(0))),
            Some(passwd("Alice", Uid::from_raw(u32::MAX))),
        ] {
            assert!(active_uid(alice, account).is_err());
        }
        assert!(active_uid(root, Some(passwd("root", ALICE))).is_err());
        // A lossily decoded name cannot prove which account it was.
        let lossy = "a\u{fffd}";
        assert!(active_uid(&lossy.parse().unwrap(), Some(passwd(lossy, ALICE))).is_err());
    }

    #[test]
    fn explicit_target_bypasses_environment_and_passwd() {
        for name in ["deleted-account", "root"] {
            let explicit: UserName = name.parse().unwrap();
            let actual = resolve(
                Some(explicit.clone()),
                || -> std::vec::IntoIter<_> { panic!("unexpected environment lookup") },
                |_| panic!("unexpected name lookup"),
                |_| panic!("unexpected UID lookup"),
            )
            .unwrap();
            assert_eq!(actual, (explicit, None));
        }
    }

    #[test]
    fn each_wrapper_resolves_an_exact_name_and_uid() {
        // The sudo fixture's invoking GID is deliberately not Alice's primary GID.
        for entries in [SUDO, DOAS, PKEXEC] {
            let actual = resolve(
                None,
                env(entries),
                |name| {
                    assert_eq!(name, "Alice");
                    Ok(Some(passwd(name, ALICE)))
                },
                |uid| {
                    assert_eq!(uid, ALICE);
                    Ok(Some(passwd("Alice", uid)))
                },
            )
            .unwrap();
            let (name, uid) = actual;
            assert_eq!(name.as_str(), "Alice");
            assert_eq!(uid, Some(ALICE));
            let reassigned = passwd("Alice", Uid::from_raw(2001));
            assert!(checked_uid(&name, uid, Some(reassigned)).is_err());
        }
    }

    #[test]
    fn missing_partial_or_conflicting_wrappers_do_not_reach_passwd() {
        rejects_before_passwd(&[]);
        for mask in 1..7 {
            let partial = SUDO
                .iter()
                .copied()
                .enumerate()
                .filter_map(|(index, pair)| ((mask & (1 << index)) != 0).then_some(pair))
                .collect::<Vec<_>>();
            rejects_before_passwd(&partial);
            rejects_before_passwd(&[partial.as_slice(), DOAS].concat());
            rejects_before_passwd(&[partial.as_slice(), PKEXEC].concat());
        }
        for pair in [[SUDO, DOAS], [SUDO, PKEXEC], [DOAS, PKEXEC]] {
            rejects_before_passwd(&pair.concat());
        }
        rejects_before_passwd(&[("SUDO_GID", b""), DOAS[0]]);
        for wrapper in [SUDO, DOAS, PKEXEC] {
            for &(key, value) in wrapper {
                for other in [value, b"2002".as_slice()] {
                    rejects_before_passwd(&[wrapper, &[(key, other)]].concat());
                    rejects_before_passwd(&[&[(key, other)], wrapper].concat());
                }
            }
        }
    }

    #[test]
    fn malformed_wrapper_values_do_not_reach_passwd() {
        for invalid in [
            b"".as_slice(),
            b"+1",
            b"-1",
            b" 1",
            b"1\n",
            b"1x",
            b"1\0",
            b"\xff",
            b"4294967295",
            b"4294967296",
            "１".as_bytes(),
        ] {
            rejects_before_passwd(&[SUDO[0], ("SUDO_UID", invalid), SUDO[2]]);
            rejects_before_passwd(&[SUDO[0], SUDO[1], ("SUDO_GID", invalid)]);
            rejects_before_passwd(&[("PKEXEC_UID", invalid)]);
        }
        rejects_before_passwd(&[SUDO[0], ("SUDO_UID", b"0"), SUDO[2]]);
        rejects_before_passwd(&[("PKEXEC_UID", b"0")]);
        for invalid in [
            b"".as_slice(),
            b"\xff",
            b"a\0b",
            b"a/b",
            b"root",
            "a\u{fffd}".as_bytes(),
        ] {
            rejects_before_passwd(&[("SUDO_USER", invalid), SUDO[1], SUDO[2]]);
            rejects_before_passwd(&[("DOAS_USER", invalid)]);
        }
    }

    #[test]
    fn missing_inconsistent_or_ambiguous_passwd_records_fail_closed() {
        let alice = Some(passwd("Alice", ALICE));
        let wrong_uid = Some(passwd("Alice", Uid::from_raw(1002)));
        let alias = Some(passwd("alice", ALICE));
        let unusable = |uid| Some(passwd("Alice", Uid::from_raw(uid)));
        for (entries, named, numbered) in [
            (SUDO, wrong_uid.clone(), wrong_uid.clone()),
            (DOAS, None, alice.clone()),
            (DOAS, alias.clone(), alice.clone()),
            (DOAS, alice.clone(), None),
            (DOAS, alice.clone(), alias),
            (DOAS, alice.clone(), wrong_uid.clone()),
            (DOAS, unusable(0), unusable(0)),
            (DOAS, unusable(u32::MAX), unusable(u32::MAX)),
            (PKEXEC, alice.clone(), None),
            (PKEXEC, alice.clone(), wrong_uid),
            (PKEXEC, None, alice.clone()),
            (PKEXEC, Some(passwd("alice", ALICE)), alice.clone()),
            (PKEXEC, Some(passwd("Alice", Uid::from_raw(1002))), alice),
        ] {
            let err = resolve(None, env(entries), |_| Ok(named), |_| Ok(numbered)).unwrap_err();
            assert_eq!(err.kind(), io::ErrorKind::InvalidInput, "{entries:?}");
        }
        for name in ["", "root", "a/b", "a\u{fffd}"] {
            let err = resolve(
                None,
                env(PKEXEC),
                |_| panic!("unexpected name lookup"),
                |_| Ok(Some(passwd(name, ALICE))),
            )
            .unwrap_err();
            assert_eq!(err.kind(), io::ErrorKind::InvalidInput, "{name:?}");
        }
    }

    #[test]
    fn passwd_errors_are_propagated() {
        for entries in [DOAS, PKEXEC] {
            let name_error = resolve(
                None,
                env(entries),
                |_| Err(Errno::EIO),
                |_| Ok(Some(passwd("Alice", ALICE))),
            );
            let uid_error = resolve(
                None,
                env(entries),
                |_| Ok(Some(passwd("Alice", ALICE))),
                |_| Err(Errno::EIO),
            );
            for result in [name_error, uid_error] {
                assert_eq!(result.unwrap_err().raw_os_error(), Some(Errno::EIO as i32));
            }
        }
    }
}
