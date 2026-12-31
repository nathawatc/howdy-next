//! Atomic enrollment changes. A failed directory sync after the rename means "possibly saved": report
//! it, and never roll back or retry.

use super::{Error, Result, Snapshot, Store, lock, same_contents};
use howdy_next_files::{UserName, check_enrollment};
use rustix::{
    fs::{
        AtFlags, Dir, Mode, OFlags, RenameFlags, Stat, fchmod, fstat, fsync, openat, renameat_with,
        unlinkat,
    },
    io::{Errno, retry_on_intr},
};
use std::{
    fs::File,
    io::{self, Write},
};

impl Store {
    fn revalidate(&self, lock: &lock::Lock) -> Result<()> {
        self.check_dir()?;
        lock.revalidate(&self.dir, self.owner)?;
        Ok(())
    }

    fn rename(&self, from: &str, to: &str, flags: RenameFlags) -> rustix::io::Result<()> {
        retry_on_intr(|| {
            #[cfg(test)]
            (self.hook)(self, "rename", from)
                .map_err(|err| Errno::from_io_error(&err).unwrap_or(Errno::IO))?;
            renameat_with(&self.dir, from, &self.dir, to, flags)
        })
    }

    fn sync_dir(&self) -> Result<()> {
        #[cfg(test)]
        (self.hook)(self, "sync_dir", "")?;
        retry_on_intr(|| fsync(&self.dir))?;
        Ok(())
    }

    fn finish(&self, lock: &lock::Lock) -> Result<()> {
        self.revalidate(lock)
            .map_err(|_| Error::CommitStateUncertain)?;
        self.sync_dir().map_err(|_| Error::DurabilityUncertain)
    }

    fn matches(&self, name: &str, expected: &Stat) -> Result<()> {
        // A successful rename changes ctime. Compare the pinned inode and remaining metadata.
        if !same_contents(&self.named(name)?, expected) {
            return Err(Error::Changed);
        }
        Ok(())
    }

    fn cleanup(&self, pending: &str, expected: &Stat) -> Result<()> {
        #[cfg(test)]
        (self.hook)(self, "cleanup", pending)?;
        self.matches(pending, expected)?;
        unlinkat(&self.dir, pending, AtFlags::empty())?;
        Ok(())
    }

    /// Every committed state is complete under its real name, so a pending file is either an
    /// unneeded copy or an enrollment whose removal must be finished. Requires the writer lock.
    pub(super) fn recover(&self) -> Result<()> {
        let mut found = false;
        for entry in Dir::read_from(&self.dir)? {
            let entry = entry?;
            if UserName::is_pending(entry.file_name().to_bytes()) {
                unlinkat(&self.dir, entry.file_name(), AtFlags::empty())?;
                found = true;
            }
        }
        if found { self.sync_dir() } else { Ok(()) }
    }

    pub(super) fn write(
        &self,
        lock: &lock::Lock,
        user: &UserName,
        old: Option<&Snapshot>,
        bytes: &[u8],
        check_account: impl FnOnce() -> io::Result<()>,
    ) -> Result<()> {
        let name = user.filename();
        let pending = user.pending_write();
        self.revalidate(lock)?;
        let fd = openat(
            &self.dir,
            &pending,
            OFlags::WRONLY | OFlags::CREATE | OFlags::EXCL | OFlags::NOFOLLOW | OFlags::CLOEXEC,
            Mode::RUSR | Mode::WUSR,
        )?;
        let mut stage = File::from(fd);
        let prepare = || -> Result<Stat> {
            fchmod(&stage, Mode::RUSR | Mode::WUSR)?;
            #[cfg(test)]
            (self.hook)(self, "write", &name)?;
            stage.write_all(bytes)?;
            #[cfg(test)]
            (self.hook)(self, "sync_file", &name)?;
            stage.sync_all()?;
            let info = fstat(&stage)?;
            check_enrollment(&info, self.owner)?;
            if info.st_mode & 0o7777 != 0o600 || usize::try_from(info.st_size) != Ok(bytes.len()) {
                return Err(io::Error::other("unexpected staged enrollment metadata").into());
            }
            // The store lock does not stop account changes. Check after staging and before publication.
            check_account()?;
            self.revalidate(lock)?;
            self.matches(&pending, &info)?;
            if let Some(snapshot) = old {
                snapshot.check(&self.named(&name)?)?;
            }
            #[cfg(test)]
            (self.hook)(self, "commit", &name)?;
            let flags = if old.is_some() {
                RenameFlags::EXCHANGE
            } else {
                RenameFlags::NOREPLACE
            };
            match self.rename(&pending, &name, flags) {
                Ok(()) => Ok(info),
                Err(Errno::EXIST | Errno::NOENT) => Err(Error::Changed),
                Err(e) => Err(rename_error(e)),
            }
        };
        let staged = match prepare() {
            Ok(info) => info,
            Err(error) => {
                // Only remove our own inode. A failed network rename can have taken effect.
                let abort = || -> Result<()> {
                    self.revalidate(lock)?;
                    self.cleanup(&pending, &fstat(&stage)?)?;
                    self.sync_dir()
                };
                abort().map_err(|_| Error::CommitStateUncertain)?;
                return Err(error);
            }
        };
        self.revalidate(lock)
            .and_then(|()| self.matches(&name, &staged))
            .map_err(|_| Error::CommitStateUncertain)?;
        if let Some(previous) = old {
            let displaced = self
                .named(&pending)
                .map_err(|_| Error::CommitStateUncertain)?;
            if !same_contents(&displaced, &previous.info) {
                let restore = || -> Result<()> {
                    #[cfg(test)]
                    (self.hook)(self, "rollback", &name)?;
                    self.revalidate(lock)?;
                    self.matches(&name, &staged)?;
                    self.matches(&pending, &displaced)?;
                    self.rename(&pending, &name, RenameFlags::EXCHANGE)?;
                    self.matches(&name, &displaced)?;
                    // Persist the restored target before destroying the rejected stage.
                    self.sync_dir()?;
                    self.revalidate(lock)?;
                    self.matches(&name, &displaced)?;
                    self.cleanup(&pending, &staged)?;
                    self.sync_dir()
                };
                restore().map_err(|_| Error::CommitStateUncertain)?;
                return Err(Error::Changed);
            }
            if self.cleanup(&pending, &previous.info).is_err() {
                self.finish(lock)?;
                return Err(Error::CleanupPending);
            }
        }
        self.finish(lock)
    }

    pub(super) fn delete(&self, lock: &lock::Lock, snapshot: &Snapshot) -> Result<()> {
        let name = snapshot.user.filename();
        let pending = snapshot.user.pending_removal();
        self.revalidate(lock)?;
        snapshot.check(&self.named(&name)?)?;
        #[cfg(test)]
        (self.hook)(self, "commit", &name)?;
        match self.rename(&name, &pending, RenameFlags::NOREPLACE) {
            Ok(()) => (),
            Err(Errno::NOENT) => return Err(Error::Changed),
            Err(e) => {
                self.matches(&name, &snapshot.info)
                    .map_err(|_| Error::CommitStateUncertain)?;
                return Err(rename_error(e));
            }
        }
        let moved = self
            .named(&pending)
            .map_err(|_| Error::CommitStateUncertain)?;
        let remove = || -> Result<()> {
            #[cfg(test)]
            (self.hook)(self, "unlink", &name)?;
            self.revalidate(lock)?;
            self.cleanup(&pending, &snapshot.info)
        };
        if let Err(error) = remove() {
            let restore = || -> Result<()> {
                self.revalidate(lock)?;
                self.matches(&pending, &moved)?;
                self.rename(&pending, &name, RenameFlags::NOREPLACE)?;
                self.matches(&name, &moved)?;
                self.sync_dir()
            };
            restore().map_err(|_| Error::CommitStateUncertain)?;
            return Err(error);
        }
        self.finish(lock)
    }
}

fn rename_error(error: Errno) -> Error {
    match error {
        Errno::INVAL | Errno::NOSYS | Errno::OPNOTSUPP => io::Error::new(
            io::ErrorKind::Unsupported,
            format!("the filesystem does not support the required atomic rename: {error}"),
        )
        .into(),
        error => error.into(),
    }
}
