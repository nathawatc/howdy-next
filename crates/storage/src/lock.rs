#![forbid(unsafe_code)]

use std::io;

use rustix::{
    fd::{AsRawFd, OwnedFd},
    fs::{FlockOperation, Mode, OFlags, flock, fstat, openat},
    io::Errno,
};

use howdy_next_files::WRITER_LOCK as NAME;
const ACCESS: OFlags = OFlags::RDWR.union(OFlags::CLOEXEC);

/// Exclusive namespace writer lock, released when dropped.
#[derive(Debug)]
pub struct Lock {
    fd: OwnedFd,
}

/// Acquires the writer lock in an already trusted, pinned directory.
/// The lock must be owned by `owner` with exactly mode `0600`; it is never repaired.
/// Reopening an existing lock requires procfs.
pub fn acquire(dir: &OwnedFd, owner: u32) -> io::Result<Lock> {
    let fd = open_existing(dir, owner)?;
    let lock = Lock { fd };
    lock.revalidate(dir, owner)?;
    rustix::io::retry_on_intr(|| flock(&lock.fd, FlockOperation::LockExclusive))?;
    lock.revalidate(dir, owner)?;
    Ok(lock)
}

impl Lock {
    /// Confirms the trusted directory still names this private lock. Call again before commit.
    pub fn revalidate(&self, dir: &OwnedFd, owner: u32) -> io::Result<()> {
        howdy_next_files::check_writer_lock(dir, &self.fd, owner)
    }
}

fn open_existing(dir: &OwnedFd, owner: u32) -> io::Result<OwnedFd> {
    // Inspect without opening a device or FIFO, then reopen only the pinned inode.
    let pin = openat(
        dir,
        NAME,
        OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let pinned = fstat(&pin)?;
    howdy_next_files::check_writer_lock(dir, &pin, owner)?;
    let proc = howdy_next_files::thread_descriptors()?;
    // NFS requires a write-capable descriptor for an exclusive flock.
    let fd = openat(&proc, pin.as_raw_fd().to_string(), ACCESS, Mode::empty())?;
    if !howdy_next_files::same_file(&pinned, &fstat(&fd)?) {
        return Err(Errno::STALE.into());
    }
    Ok(fd)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        fs,
        os::unix::fs::{PermissionsExt, symlink},
    };

    fn provision(path: &std::path::Path) {
        fs::write(path, []).unwrap();
        fs::set_permissions(path, fs::Permissions::from_mode(0o600)).unwrap();
    }

    fn namespace() -> (tempfile::TempDir, OwnedFd, u32) {
        let temp = tempfile::tempdir().unwrap();
        fs::set_permissions(temp.path(), fs::Permissions::from_mode(0o700)).unwrap();
        let dir = openat(
            rustix::fs::CWD,
            temp.path(),
            OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
            Mode::empty(),
        )
        .unwrap();
        let owner = fstat(&dir).unwrap().st_uid;
        (temp, dir, owner)
    }

    #[test]
    fn require_provisioned_lock_then_reopen_exclusively() {
        let (temp, dir, owner) = namespace();
        assert_eq!(
            acquire(&dir, owner).unwrap_err().kind(),
            io::ErrorKind::NotFound
        );
        provision(&temp.path().join(NAME));
        let created = acquire(&dir, owner).unwrap();
        let contender = open_existing(&dir, owner).unwrap();
        let try_lock = || flock(&contender, FlockOperation::NonBlockingLockExclusive);
        assert_eq!(try_lock(), Err(Errno::WOULDBLOCK));
        drop(created);
        try_lock().unwrap();
        drop(contender);
        acquire(&dir, owner).unwrap();
    }

    #[test]
    fn a_second_writer_waits_and_notices_a_replaced_lock() {
        for replaced in [false, true] {
            let (temp, dir, owner) = namespace();
            let path = temp.path().join(NAME);
            provision(&path);
            let held = acquire(&dir, owner).unwrap();
            let inode = format!(":{} ", fstat(&held.fd).unwrap().st_ino);
            std::thread::scope(|scope| {
                let waiter = scope.spawn(|| acquire(&dir, owner));
                let deadline = std::time::Instant::now() + std::time::Duration::from_secs(5);
                // The kernel marks a blocked request with an arrow.
                while !fs::read_to_string("/proc/locks")
                    .unwrap()
                    .lines()
                    .any(|line| line.contains("->") && line.contains(&inode))
                {
                    assert!(!waiter.is_finished(), "the second writer did not wait");
                    assert!(std::time::Instant::now() < deadline);
                    std::thread::yield_now();
                }
                if replaced {
                    fs::rename(&path, temp.path().join("old")).unwrap();
                    provision(&path);
                }
                drop(held);
                let result = waiter.join().unwrap();
                assert_eq!(result.is_err(), replaced, "{result:?}");
            });
        }
    }

    #[test]
    fn rejects_replacement_and_unlink() {
        let (temp, dir, owner) = namespace();
        let path = temp.path().join(NAME);
        provision(&path);
        let held = acquire(&dir, owner).unwrap();
        fs::rename(&path, temp.path().join("old")).unwrap();
        provision(&path);
        let replacement = acquire(&dir, owner).unwrap();
        assert_eq!(
            held.revalidate(&dir, owner).unwrap_err().raw_os_error(),
            Some(Errno::STALE.raw_os_error())
        );
        replacement.revalidate(&dir, owner).unwrap();
        fs::remove_file(&path).unwrap();
        assert_eq!(
            replacement.revalidate(&dir, owner).unwrap_err().kind(),
            io::ErrorKind::NotFound
        );
    }

    #[test]
    fn rejects_bad_metadata_without_repair() {
        let (temp, dir, owner) = namespace();
        let path = temp.path().join(NAME);
        provision(&path);
        let held = acquire(&dir, owner).unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o640)).unwrap();
        assert_eq!(
            held.revalidate(&dir, owner).unwrap_err().kind(),
            io::ErrorKind::PermissionDenied
        );
        drop(held);
        for mode in [0o400, 0o640, 0o700, 0o4600] {
            fs::set_permissions(&path, fs::Permissions::from_mode(mode)).unwrap();
            assert_eq!(
                acquire(&dir, owner).unwrap_err().kind(),
                io::ErrorKind::PermissionDenied
            );
            assert_eq!(
                fs::metadata(&path).unwrap().permissions().mode() & 0o7777,
                mode
            );
        }
        fs::set_permissions(&path, fs::Permissions::from_mode(0o600)).unwrap();
        assert_eq!(
            acquire(&dir, owner ^ 1).unwrap_err().kind(),
            io::ErrorKind::PermissionDenied
        );
        fs::hard_link(&path, temp.path().join("alias")).unwrap();
        assert_eq!(
            acquire(&dir, owner).unwrap_err().kind(),
            io::ErrorKind::InvalidData
        );
    }

    #[test]
    fn rejects_symlink_fifo_and_directory() {
        let (temp, dir, owner) = namespace();
        let path = temp.path().join(NAME);
        let target = temp.path().join("target");
        fs::write(&target, b"untouched").unwrap();
        fs::set_permissions(&target, fs::Permissions::from_mode(0o600)).unwrap();
        symlink(&target, &path).unwrap();
        assert_eq!(
            acquire(&dir, owner).unwrap_err().kind(),
            io::ErrorKind::InvalidData
        );
        assert_eq!(fs::read(&target).unwrap(), b"untouched");
        fs::remove_file(&path).unwrap();
        rustix::fs::mkfifoat(&dir, NAME, Mode::RUSR | Mode::WUSR).unwrap();
        assert_eq!(
            acquire(&dir, owner).unwrap_err().kind(),
            io::ErrorKind::InvalidData
        );
        fs::remove_file(&path).unwrap();
        fs::create_dir(&path).unwrap();
        assert_eq!(
            acquire(&dir, owner).unwrap_err().kind(),
            io::ErrorKind::InvalidData
        );
    }
}
