use super::*;
use std::{
    fs,
    os::unix::fs::{MetadataExt, PermissionsExt, symlink},
    str::FromStr,
};

fn fixture() -> (tempfile::TempDir, Store, UserName) {
    let temp = tempfile::tempdir().unwrap();
    fs::set_permissions(temp.path(), fs::Permissions::from_mode(0o700)).unwrap();
    let lock = temp.path().join(howdy_next_files::WRITER_LOCK);
    fs::write(&lock, []).unwrap();
    fs::set_permissions(lock, fs::Permissions::from_mode(0o600)).unwrap();
    let dir = File::open(temp.path()).unwrap().into();
    let owner = fstat(&dir).unwrap().st_uid;
    let store = Store {
        dir,
        owner,
        path: Some(temp.path().to_owned()),
        hook: |_, _, _| Ok(()),
    };
    (temp, store, UserName::from_str("alice").unwrap())
}

fn is_settled(dir: &OwnedFd) -> bool {
    !rustix::fs::Dir::read_from(dir)
        .unwrap()
        .any(|entry| UserName::is_pending(entry.unwrap().file_name().to_bytes()))
}

fn append(store: &Store, user: &UserName) -> Result<u32> {
    let mut vector = [0.0; 128];
    vector[0] = 1.0;
    store.append(
        user,
        None,
        1,
        vec![Embedding::from_normalized(vector).unwrap()],
        || Ok(()),
    )
}

#[test]
fn append_checks_account_under_lock_before_publication() {
    use rustix::fs::{FlockOperation, flock};
    for existing in [false, true] {
        let (temp, store, user) = fixture();
        if existing {
            append(&store, &user).unwrap();
        }
        let target = temp.path().join(user.filename());
        let before = fs::read(&target).ok();
        let lock = File::open(temp.path().join(howdy_next_files::WRITER_LOCK)).unwrap();
        let result = store.append(
            &user,
            None,
            2,
            vec![Embedding::normalize([1.; 128]).unwrap()],
            || {
                assert_eq!(
                    flock(&lock, FlockOperation::NonBlockingLockShared),
                    Err(Errno::WOULDBLOCK)
                );
                assert!(temp.path().join(user.pending_write()).try_exists().unwrap());
                Err(io::ErrorKind::PermissionDenied.into())
            },
        );
        assert!(matches!(result, Err(Error::Io(e)) if e.kind() == io::ErrorKind::PermissionDenied));
        assert_eq!(fs::read(target).ok(), before);
        assert!(is_settled(&store.dir));
    }
}

#[test]
fn append_assigns_ids_and_lists_entries() {
    let (_temp, store, user) = fixture();
    assert_eq!(append(&store, &user).unwrap(), 0);
    assert_eq!(append(&store, &user).unwrap(), 1);
    let entries = store.inspect(&user).unwrap().unwrap().entries().unwrap();
    assert_eq!(entries.iter().map(Entry::id).collect::<Vec<_>>(), [0, 1]);
    assert_eq!(entries[1].label(), "Model #1");
}

#[test]
fn append_continues_after_the_highest_id_until_exhaustion() {
    for (highest, expected) in [(10, Some(11)), (u32::MAX, None)] {
        let (temp, store, user) = fixture();
        let target = temp.path().join(user.filename());
        let sample = Embedding::normalize([1.; 128]).unwrap();
        // The highest ID need not be the last one.
        let stored = [highest, 2]
            .map(|id| Entry::new(id, "stored".into(), 1, vec![sample.clone()]).unwrap());
        let before = codec::encode(&stored).unwrap();
        fs::write(&target, &before).unwrap();
        fs::set_permissions(&target, fs::Permissions::from_mode(0o600)).unwrap();
        let result = append(&store, &user);
        if let Some(id) = expected {
            assert_eq!(result.unwrap(), id);
            let entries = store.inspect(&user).unwrap().unwrap().entries().unwrap();
            assert_eq!(entries[2].label(), format!("Model #{id}"));
        } else {
            assert!(matches!(result, Err(Error::IdExhausted)));
            assert_eq!(fs::read(&target).unwrap(), before);
        }
    }
}

#[test]
fn trust_loss_before_publication_keeps_the_target_and_stage() {
    for directory_loss in [false, true] {
        let (temp, store, user) = fixture();
        append(&store, &user).unwrap();
        let target = temp.path().join(user.filename());
        let before = fs::read(&target).unwrap();
        let result = store.append(
            &user,
            None,
            2,
            vec![Embedding::normalize([1.; 128]).unwrap()],
            || {
                if directory_loss {
                    fs::set_permissions(temp.path(), fs::Permissions::from_mode(0o720))
                } else {
                    let lock = temp.path().join(howdy_next_files::WRITER_LOCK);
                    fs::remove_file(&lock)?;
                    fs::write(&lock, [])?;
                    fs::set_permissions(lock, fs::Permissions::from_mode(0o600))
                }
            },
        );
        assert!(matches!(result, Err(Error::CommitStateUncertain)));
        assert_eq!(fs::read(&target).unwrap(), before);
        assert!(temp.path().join(user.pending_write()).try_exists().unwrap());
    }
}

#[test]
fn same_size_rewrite_with_restored_mtime_invalidates_a_snapshot() {
    let (temp, store, user) = fixture();
    append(&store, &user).unwrap();
    let target = temp.path().join(user.filename());
    let stale = store.inspect(&user).unwrap().unwrap();
    let info = fs::metadata(&target).unwrap();
    let mut bytes = fs::read(&target).unwrap();
    bytes.reverse();
    // Coarse kernel timestamps may otherwise give the rewrite the same ctime.
    std::thread::sleep(std::time::Duration::from_millis(20));
    fs::write(&target, &bytes).unwrap();
    File::options()
        .write(true)
        .open(&target)
        .unwrap()
        .set_times(fs::FileTimes::new().set_modified(info.modified().unwrap()))
        .unwrap();
    assert!(same_contents(&stale.info, &fstat(&stale.file).unwrap()));
    assert!(matches!(store.clear(&stale), Err(Error::Changed)));
    assert!(matches!(store.remove(&stale, 0), Err(Error::Changed)));
    assert_eq!(fs::read(&target).unwrap(), bytes);
}

#[test]
fn every_compared_property_distinguishes_files() {
    let info = fstat(tempfile::tempfile().unwrap()).unwrap();
    assert!(same_contents(&info, &info));
    let changes: [fn(&mut Stat); 8] = [
        |other| other.st_dev ^= 1,
        |other| other.st_ino ^= 1,
        |other| other.st_size += 1,
        |other| other.st_mtime -= 1,
        |other| other.st_mtime_nsec ^= 1,
        |other| other.st_mode ^= 1,
        |other| other.st_uid ^= 1,
        |other| other.st_nlink += 1,
    ];
    for (index, change) in changes.into_iter().enumerate() {
        let mut other = info;
        change(&mut other);
        assert!(!same_contents(&info, &other), "{index}");
    }
}

#[test]
fn remove_by_id_and_last_entry() {
    let (_temp, store, user) = fixture();
    append(&store, &user).unwrap();
    append(&store, &user).unwrap();
    let snapshot = store.inspect(&user).unwrap().unwrap();
    store.remove(&snapshot, 0).unwrap();
    assert_eq!(
        store.inspect(&user).unwrap().unwrap().entries().unwrap()[0].id(),
        1
    );
    let snapshot = store.inspect(&user).unwrap().unwrap();
    store.remove(&snapshot, 1).unwrap();
    assert!(store.inspect(&user).unwrap().is_none());
}

#[test]
fn stale_snapshots_cannot_clear_or_remove_after_mutation() {
    let (_temp, store, user) = fixture();
    append(&store, &user).unwrap();
    let stale = store.inspect(&user).unwrap().unwrap();
    append(&store, &user).unwrap();
    assert!(matches!(store.clear(&stale), Err(Error::Changed)));
    assert!(matches!(store.remove(&stale, 0), Err(Error::Changed)));
}

#[test]
fn clear_removes_damaged_empty_and_oversized_files_but_append_rejects_them() {
    let (temp, store, user) = fixture();
    for bytes in [
        Vec::new(),
        b"damaged".to_vec(),
        vec![0; howdy_next_enrollment::MAX_BYTES + 1],
    ] {
        let path = temp.path().join(user.filename());
        fs::write(&path, &bytes).unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o600)).unwrap();
        let snapshot = store.inspect(&user).unwrap().unwrap();
        assert!(snapshot.entries().is_err());
        assert!(matches!(append(&store, &user), Err(Error::Codec(_))));
        assert_eq!(fs::read(path).unwrap(), bytes);
        store.clear(&snapshot).unwrap();
        assert!(store.inspect(&user).unwrap().is_none());
    }
}

#[test]
fn rejects_untrusted_parent_and_leaf_metadata() {
    let (temp, store, user) = fixture();
    append(&store, &user).unwrap();
    let leaf = temp.path().join(user.filename());
    for mode in [0o640, 0o700] {
        fs::set_permissions(&leaf, fs::Permissions::from_mode(mode)).unwrap();
        assert!(
            matches!(store.inspect(&user), Err(Error::Io(error)) if error.kind() == io::ErrorKind::PermissionDenied)
        );
    }

    fs::set_permissions(&leaf, fs::Permissions::from_mode(0o600)).unwrap();
    fs::hard_link(&leaf, temp.path().join("hardlink")).unwrap();
    assert!(
        matches!(store.inspect(&user), Err(Error::Io(error)) if error.kind() == io::ErrorKind::InvalidData)
    );
    fs::remove_file(temp.path().join("hardlink")).unwrap();
    fs::remove_file(&leaf).unwrap();
    symlink(temp.path().join("target"), &leaf).unwrap();
    assert!(store.inspect(&user).is_err());

    fs::remove_file(&leaf).unwrap();
    for mode in [0o750, 0o701, 0o755, 0o720, 0o2700] {
        fs::set_permissions(temp.path(), fs::Permissions::from_mode(mode)).unwrap();
        assert!(
            matches!(store.inspect(&user), Err(Error::Changed)),
            "mode {mode:#o}"
        );
    }
}

#[test]
fn creates_private_files_and_rejects_changed_directory_identity() {
    let (temp, store, user) = fixture();
    append(&store, &user).unwrap();
    let leaf = fs::metadata(temp.path().join(user.filename())).unwrap();
    assert_eq!(leaf.permissions().mode() & 0o7777, 0o600);
    assert_eq!(leaf.uid(), store.owner);
    assert_eq!(leaf.nlink(), 1);

    let other = tempfile::tempdir().unwrap();
    fs::set_permissions(other.path(), fs::Permissions::from_mode(0o700)).unwrap();
    let mut store = store;
    store.path = Some(other.path().to_owned());
    assert!(matches!(store.inspect(&user), Err(Error::Changed)));
    store.path = Some(temp.path().to_owned());
    let wrong_owner = Store {
        owner: store.owner ^ 1,
        ..store
    };
    assert!(matches!(wrong_owner.inspect(&user), Err(Error::Changed)));
}

fn fail_at<const N: usize>(_: &Store, step: &str, _: &str) -> io::Result<()> {
    if step == ["write", "sync_file", "commit", "unlink", "sync_dir"][N] {
        Err(io::Error::other("injected I/O failure"))
    } else {
        Ok(())
    }
}

#[test]
fn failed_writes_do_not_publish_partial_files_or_leave_stages() {
    for existing in [false, true] {
        for fail in [fail_at::<0>, fail_at::<1>, fail_at::<2>] {
            let (temp, mut store, user) = fixture();
            if existing {
                append(&store, &user).unwrap();
            }
            let target = temp.path().join(user.filename());
            let before = fs::read(&target).ok();
            store.hook = fail;
            assert!(matches!(append(&store, &user), Err(Error::Io(_))));
            assert_eq!(fs::read(&target).ok(), before);
            assert!(!temp.path().join(user.pending_write()).try_exists().unwrap());
        }
    }
}

fn replace_at_commit(store: &Store, step: &str, name: &str) -> io::Result<()> {
    if step == "commit" {
        let dir = store.path.as_ref().unwrap();
        let new = dir.join("replacement");
        fs::write(&new, b"other")?;
        fs::set_permissions(&new, fs::Permissions::from_mode(0o600))?;
        fs::rename(new, dir.join(name))?;
    }
    Ok(())
}

#[test]
fn racing_replacements_survive_create_exchange_and_delete() {
    for (existing, deletion) in [(false, false), (true, false), (true, true)] {
        let (temp, mut store, user) = fixture();
        if existing {
            append(&store, &user).unwrap();
        }
        store.hook = replace_at_commit;
        let result = if deletion {
            store.clear(&store.inspect(&user).unwrap().unwrap())
        } else {
            append(&store, &user).map(drop)
        };
        assert!(matches!(result, Err(Error::Changed)));
        assert_eq!(
            fs::read(temp.path().join(user.filename())).unwrap(),
            b"other"
        );
        assert!(is_settled(&store.dir));
    }
}

#[test]
fn failed_rollback_keeps_the_update_and_recovers_on_the_next_write() {
    let (temp, mut store, user) = fixture();
    append(&store, &user).unwrap();
    store.hook = |s, step, name| {
        replace_at_commit(s, step, name)?;
        if step == "rollback" {
            return Err(io::Error::other("rollback failed"));
        }
        Ok(())
    };
    assert!(matches!(
        append(&store, &user),
        Err(Error::CommitStateUncertain)
    ));
    let pending = temp.path().join(user.pending_write());
    assert_eq!(fs::read(&pending).unwrap(), b"other");
    let count = || {
        store
            .inspect(&user)
            .unwrap()
            .unwrap()
            .entries()
            .unwrap()
            .len()
    };
    assert_eq!(count(), 2);
    let store = Store {
        hook: |_, _, _| Ok(()),
        ..store
    };
    // Any account's next write recovers the whole directory.
    append(&store, &UserName::from_str("bob").unwrap()).unwrap();
    assert!(is_settled(&store.dir));
    let entries = store.inspect(&user).unwrap().unwrap().entries().unwrap();
    assert_eq!(entries.len(), 2);
}

#[test]
fn interrupted_writers_leave_a_usable_account_that_the_next_lock_recovers() {
    // A stage may be partial; a displaced or removed file is complete. None may come back.
    for (enrolled, removal) in [(true, false), (false, false), (false, true)] {
        let (temp, store, user) = fixture();
        append(&store, &user).unwrap();
        let target = temp.path().join(user.filename());
        if removal {
            fs::rename(&target, temp.path().join(user.pending_removal())).unwrap();
        } else {
            fs::write(temp.path().join(user.pending_write()), b"partial").unwrap();
            if !enrolled {
                fs::remove_file(&target).unwrap();
            }
        }
        assert_eq!(store.inspect(&user).unwrap().is_some(), enrolled);
        drop(store.lock().unwrap());
        assert!(is_settled(&store.dir));
        assert_eq!(store.inspect(&user).unwrap().is_some(), enrolled);
        assert_eq!(append(&store, &user).unwrap(), u32::from(enrolled));
    }

    // Recovery is only finished once the directory is on disk.
    let (temp, mut store, user) = fixture();
    fs::write(temp.path().join(user.pending_write()), b"partial").unwrap();
    store.hook = fail_at::<4>;
    assert!(store.lock().is_err());
}

#[test]
fn interrupted_renames_retry_install_exchange_delete_and_both_rollbacks() {
    thread_local! { static CALLS: std::cell::Cell<u32> = const { std::cell::Cell::new(0) }; }
    fn interrupt(_: &Store, step: &str, _: &str) -> io::Result<()> {
        if step == "rename" {
            CALLS.set(CALLS.get() + 1);
            if CALLS.get() % 2 == 1 {
                return Err(Errno::INTR.into());
            }
        }
        Ok(())
    }
    for (existing, deletion, race) in [
        (false, false, false),
        (true, false, false),
        (true, true, false),
        (true, false, true),
        (true, true, true),
    ] {
        let (temp, mut store, user) = fixture();
        if existing {
            append(&store, &user).unwrap();
        }
        CALLS.set(0);

        store.hook = if race {
            |s, step, name| {
                replace_at_commit(s, step, name)?;
                interrupt(s, step, name)
            }
        } else {
            interrupt
        };
        let result = if deletion {
            store.clear(&store.inspect(&user).unwrap().unwrap())
        } else {
            append(&store, &user).map(drop)
        };
        let target = temp.path().join(user.filename());
        if race {
            assert!(matches!(result, Err(Error::Changed)));
            assert_eq!(CALLS.get(), 4);
            assert_eq!(fs::read(target).unwrap(), b"other");
        } else {
            result.unwrap();
            assert_eq!(CALLS.get(), 2);
            if deletion {
                assert!(!target.try_exists().unwrap());
            } else {
                assert_eq!(
                    codec::decode(&fs::read(target).unwrap()).unwrap().len(),
                    1 + usize::from(existing)
                );
            }
        }
        assert!(is_settled(&store.dir));
    }
}

#[test]
fn rollback_sync_failure_preserves_the_restored_file() {
    for first in [true, false] {
        let (temp, mut store, user) = fixture();
        append(&store, &user).unwrap();
        store.hook = if first {
            |s, step, name| {
                replace_at_commit(s, step, name)?;
                fail_at::<4>(s, step, name)
            }
        } else {
            |s, step, name| {
                replace_at_commit(s, step, name)?;
                if step == "sync_dir" && is_settled(&s.dir) {
                    return Err(io::Error::other("cleanup sync failed"));
                }
                Ok(())
            }
        };
        assert!(matches!(
            append(&store, &user),
            Err(Error::CommitStateUncertain)
        ));
        assert_eq!(
            fs::read(temp.path().join(user.filename())).unwrap(),
            b"other"
        );
        let pending = temp.path().join(user.pending_write());
        assert_eq!(pending.try_exists().unwrap(), first);
        if first {
            assert_eq!(codec::decode(&fs::read(pending).unwrap()).unwrap().len(), 2);
        }
    }
}

#[test]
fn failed_exchange_cleanup_keeps_the_commit_and_the_next_write_recovers() {
    let (temp, mut store, user) = fixture();
    append(&store, &user).unwrap();
    let target = temp.path().join(user.filename());
    let previous = fs::read(&target).unwrap();
    store.hook = |_, step, _| {
        if step == "cleanup" {
            return Err(io::Error::other("unlink failed"));
        }
        Ok(())
    };
    assert!(matches!(append(&store, &user), Err(Error::CleanupPending)));
    assert_eq!(
        fs::read(temp.path().join(user.pending_write())).unwrap(),
        previous
    );
    assert_eq!(codec::decode(&fs::read(target).unwrap()).unwrap().len(), 2);
    store.hook = |_, _, _| Ok(());
    assert_eq!(append(&store, &user).unwrap(), 2);
    assert!(is_settled(&store.dir));

    // Uncertain durability matters more than the leftover file.
    store.hook = |_, step, _| match step {
        "cleanup" | "sync_dir" => Err(io::Error::other("I/O failed")),
        _ => Ok(()),
    };
    assert!(matches!(
        append(&store, &user),
        Err(Error::DurabilityUncertain)
    ));
}

#[test]
fn unlink_failure_restores_the_file_but_sync_failure_reports_a_commit() {
    let (temp, mut store, user) = fixture();
    append(&store, &user).unwrap();
    let target = temp.path().join(user.filename());
    let before = fs::read(&target).unwrap();
    store.hook = fail_at::<3>;
    assert!(matches!(
        store.clear(&store.inspect(&user).unwrap().unwrap()),
        Err(Error::Io(_))
    ));
    assert_eq!(fs::read(&target).unwrap(), before);
    assert!(
        !temp
            .path()
            .join(user.pending_removal())
            .try_exists()
            .unwrap()
    );
    store.hook = fail_at::<4>;
    assert!(matches!(
        append(&store, &user),
        Err(Error::DurabilityUncertain)
    ));
    let current = store.inspect(&user).unwrap().unwrap();
    assert_eq!(current.entries().unwrap().len(), 2);
    assert!(matches!(
        store.clear(&current),
        Err(Error::DurabilityUncertain)
    ));
    assert!(!target.try_exists().unwrap());
    assert!(matches!(
        append(&store, &user),
        Err(Error::DurabilityUncertain)
    ));
    assert_eq!(
        store
            .inspect(&user)
            .unwrap()
            .unwrap()
            .entries()
            .unwrap()
            .len(),
        1
    );
}

fn lose_trust_at_unlink<const DIRECTORY: bool>(
    store: &Store,
    step: &str,
    _: &str,
) -> io::Result<()> {
    if step != "unlink" {
        return Ok(());
    }
    let path = store.path.as_ref().unwrap();
    if DIRECTORY {
        fs::set_permissions(path, fs::Permissions::from_mode(0o720))?;
    } else {
        fs::rename(path.join(".writers.lock"), path.join(".writers.lock.old"))?;
        fs::write(path.join(".writers.lock"), b"replacement lock")?;
        fs::set_permissions(
            path.join(".writers.lock"),
            fs::Permissions::from_mode(0o600),
        )?;
    }
    Ok(())
}

#[test]
fn failed_removal_rollback_never_discards_the_only_copy() {
    fn fail_restore<const SYNC: bool>(_: &Store, step: &str, from: &str) -> io::Result<()> {
        if step == "unlink"
            || (SYNC && step == "sync_dir")
            || (!SYNC && step == "rename" && from.ends_with(".remove"))
        {
            return Err(Errno::IO.into());
        }
        Ok(())
    }
    for restored in [false, true] {
        for remove_last in [false, true] {
            let (temp, mut store, user) = fixture();
            append(&store, &user).unwrap();
            let snapshot = store.inspect(&user).unwrap().unwrap();
            let target = temp.path().join(user.filename());
            let pending = temp.path().join(user.pending_removal());
            let original = fs::read(&target).unwrap();
            store.hook = if restored {
                fail_restore::<true>
            } else {
                fail_restore::<false>
            };
            let result = if remove_last {
                store.remove(&snapshot, 0)
            } else {
                store.clear(&snapshot)
            };
            assert!(matches!(result, Err(Error::CommitStateUncertain)));
            let (kept, absent) = if restored {
                (target, pending)
            } else {
                (pending, target)
            };
            assert_eq!(fs::read(kept).unwrap(), original);
            assert!(!absent.try_exists().unwrap());
        }
    }
}

#[test]
fn a_failed_removal_never_overwrites_a_newer_file() {
    let (temp, mut store, user) = fixture();
    append(&store, &user).unwrap();
    let target = temp.path().join(user.filename());
    let original = fs::read(&target).unwrap();
    store.hook = |store, step, name| {
        if step == "unlink" {
            fs::write(store.path.as_ref().unwrap().join(name), b"newer")?;
            return Err(io::Error::other("unlink failed"));
        }
        Ok(())
    };
    let result = store.clear(&store.inspect(&user).unwrap().unwrap());
    assert!(matches!(result, Err(Error::CommitStateUncertain)));
    assert_eq!(fs::read(target).unwrap(), b"newer");
    let pending = temp.path().join(user.pending_removal());
    assert_eq!(fs::read(pending).unwrap(), original);
}

#[test]
fn removal_interrupted_by_trust_loss_is_finished_by_the_next_writer() {
    for directory_loss in [false, true] {
        for remove_last in [false, true] {
            let (temp, mut store, user) = fixture();
            append(&store, &user).unwrap();
            let snapshot = store.inspect(&user).unwrap().unwrap();
            let original = fs::read(temp.path().join(user.filename())).unwrap();
            store.hook = if directory_loss {
                lose_trust_at_unlink::<true>
            } else {
                lose_trust_at_unlink::<false>
            };
            let result = if remove_last {
                store.remove(&snapshot, 0)
            } else {
                store.clear(&snapshot)
            };
            assert!(matches!(result, Err(Error::CommitStateUncertain)));

            let pending = temp.path().join(user.pending_removal());
            assert_eq!(fs::read(&pending).unwrap(), original);
            assert!(!temp.path().join(user.filename()).try_exists().unwrap());
            fs::set_permissions(temp.path(), fs::Permissions::from_mode(0o700)).unwrap();
            assert!(store.inspect(&user).unwrap().is_none());
            let retry = if remove_last {
                store.remove(&snapshot, 0)
            } else {
                store.clear(&snapshot)
            };
            assert!(matches!(retry, Err(Error::Changed)));
            assert!(is_settled(&store.dir));
        }
    }
}

#[test]
fn concurrent_removal_and_symlink_swap_at_commit_do_not_clobber_or_follow() {
    for deletion in [false, true] {
        let (temp, mut store, user) = fixture();
        append(&store, &user).unwrap();
        let snapshot = store.inspect(&user).unwrap().unwrap();
        store.hook = |s, step, name| {
            if step == "commit" {
                fs::remove_file(s.path.as_ref().unwrap().join(name))?;
            }
            Ok(())
        };
        let result = if deletion {
            store.clear(&snapshot)
        } else {
            append(&store, &user).map(drop)
        };
        assert!(matches!(result, Err(Error::Changed)));
        assert!(!temp.path().join(user.filename()).try_exists().unwrap());
        assert!(is_settled(&store.dir));
    }

    for deletion in [false, true] {
        let (temp, mut store, user) = fixture();
        append(&store, &user).unwrap();
        let snapshot = store.inspect(&user).unwrap().unwrap();
        let external = temp.path().join("external");
        fs::write(&external, b"do-not-touch").unwrap();
        store.hook = |s, step, name| {
            if step == "commit" {
                let dir = s.path.as_ref().unwrap();
                fs::remove_file(dir.join(name))?;
                symlink(dir.join("external"), dir.join(name))?;
            }
            Ok(())
        };
        let result = if deletion {
            store.clear(&snapshot)
        } else {
            append(&store, &user).map(drop)
        };
        assert!(matches!(result, Err(Error::Changed)));
        let target = temp.path().join(user.filename());
        assert!(
            fs::symlink_metadata(&target)
                .unwrap()
                .file_type()
                .is_symlink()
        );
        assert_eq!(fs::read(&external).unwrap(), b"do-not-touch");
        assert!(is_settled(&store.dir));
    }
}

#[test]
fn unsupported_and_post_effect_rename_failures_behave_safely() {
    for (existing, deletion, errno) in [
        (false, false, Errno::NOSYS),
        (true, false, Errno::INVAL),
        (true, true, Errno::NOSYS),
    ] {
        let (temp, mut store, user) = fixture();
        if existing {
            append(&store, &user).unwrap();
        }
        let before = fs::read(temp.path().join(user.filename())).ok();
        store.hook = match errno {
            Errno::NOSYS => |_, step, _| {
                if step == "rename" {
                    return Err(Errno::NOSYS.into());
                }
                Ok(())
            },
            _ => |_, step, _| {
                if step == "rename" {
                    return Err(Errno::INVAL.into());
                }
                Ok(())
            },
        };
        let result = if deletion {
            store.clear(&store.inspect(&user).unwrap().unwrap())
        } else {
            append(&store, &user).map(drop)
        };
        let Err(Error::Io(error)) = result else {
            panic!("{result:?}");
        };
        assert!(
            error
                .to_string()
                .contains("does not support the required atomic rename")
        );
        assert_eq!(fs::read(temp.path().join(user.filename())).ok(), before);
        assert!(is_settled(&store.dir));
    }

    // Ambiguous post-effect EIO on renameat2 must report CommitStateUncertain without deleting moved data.
    for deletion in [false, true] {
        let (temp, mut store, user) = fixture();
        append(&store, &user).unwrap();
        let snapshot = store.inspect(&user).unwrap().unwrap();
        let original = fs::read(temp.path().join(user.filename())).unwrap();
        store.hook = if deletion {
            |s, step, name| {
                if step == "rename" {
                    let user = UserName::from_str("alice").unwrap();
                    rustix::fs::renameat_with(
                        &s.dir,
                        name,
                        &s.dir,
                        user.pending_removal(),
                        rustix::fs::RenameFlags::NOREPLACE,
                    )?;
                    return Err(Errno::IO.into());
                }
                Ok(())
            }
        } else {
            |s, step, from| {
                if step == "rename" {
                    let user = UserName::from_str("alice").unwrap();
                    rustix::fs::renameat_with(
                        &s.dir,
                        from,
                        &s.dir,
                        user.filename(),
                        rustix::fs::RenameFlags::EXCHANGE,
                    )?;
                    return Err(Errno::IO.into());
                }
                Ok(())
            }
        };
        let result = if deletion {
            store.clear(&snapshot)
        } else {
            append(&store, &user).map(drop)
        };
        assert!(matches!(result, Err(Error::CommitStateUncertain)));
        if deletion {
            assert_eq!(
                fs::read(temp.path().join(user.pending_removal())).unwrap(),
                original
            );
        } else {
            assert_eq!(
                fs::read(temp.path().join(user.pending_write())).unwrap(),
                original
            );
        }
    }
}

#[test]
fn stale_snapshots_reject_inplace_overwrite_and_hardlinked_replacement() {
    let (temp, store, user) = fixture();
    append(&store, &user).unwrap();
    let target = temp.path().join(user.filename());
    let stale_inplace = store.inspect(&user).unwrap().unwrap();
    fs::write(&target, b"in-place").unwrap();
    assert!(matches!(store.clear(&stale_inplace), Err(Error::Changed)));
    assert!(matches!(
        store.remove(&stale_inplace, 0),
        Err(Error::Changed)
    ));

    let (temp, store, user) = fixture();
    append(&store, &user).unwrap();
    let target = temp.path().join(user.filename());
    let stale_linked = store.inspect(&user).unwrap().unwrap();
    let alias = temp.path().join("alias");
    fs::hard_link(&target, &alias).unwrap();
    let replacement = temp.path().join("replacement");
    fs::write(&replacement, fs::read(&target).unwrap()).unwrap();
    fs::set_permissions(&replacement, fs::Permissions::from_mode(0o600)).unwrap();
    fs::rename(&replacement, &target).unwrap();
    // Old inode still has st_nlink == 1 via alias, so snapshot must still detect the swap.
    assert!(matches!(store.clear(&stale_linked), Err(Error::Changed)));
    assert!(matches!(
        store.remove(&stale_linked, 0),
        Err(Error::Changed)
    ));
}

#[test]
#[ignore = "run with the fsync system call denied"]
fn installed_changes_report_a_failed_sync() {
    let (temp, store, user) = fixture();
    // The file sync fails before publication, and so does the directory sync of the cleanup.
    assert!(matches!(
        append(&store, &user),
        Err(Error::CommitStateUncertain)
    ));
    let target = temp.path().join(user.filename());
    assert!(!target.exists());
    fs::write(&target, b"old").unwrap();
    fs::set_permissions(&target, fs::Permissions::from_mode(0o600)).unwrap();
    let snapshot = store.inspect(&user).unwrap().unwrap();
    assert!(matches!(
        store.clear(&snapshot),
        Err(Error::DurabilityUncertain)
    ));
}
