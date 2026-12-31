//! CLI-only enrollment mutations. Neither the privileged reader nor PAM needs a writer.
//!
//! An account's file is always a complete enrollment. Every writer holds `.writers.lock`. The package
//! creates that file, and an upgrade must keep its inode.
//!
//! An interrupted writer can leave `.<name>.write` or `.<name>.remove`. Opening the store or writing
//! to it deletes them. Never restore one: it can bring back a face that was removed.
#![forbid(unsafe_code)]

mod lock;
#[cfg(test)]
mod tests;
mod transaction;

use howdy_next_enrollment::{self as codec, Entry};
use howdy_next_files::{
    UserName, check_enrollment, enrollment_directory, lookup_enrollment, same_file,
};
use howdy_next_template::Embedding;
use rustix::{
    fd::OwnedFd,
    fs::{AtFlags, Mode, OFlags, Stat, fstat, openat, statat},
    io::Errno,
};
use std::{fs::File, io, os::unix::fs::FileExt};

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("enrollment I/O failed: {0}")]
    Io(#[from] io::Error),
    #[error(transparent)]
    Codec(#[from] codec::Error),
    #[error("enrollment changed; inspect it again before retrying")]
    Changed,
    #[error("enrollment ID space exhausted")]
    IdExhausted,
    #[error("change committed but directory sync failed; durability uncertain")]
    DurabilityUncertain,
    #[error("cannot confirm the change; list the enrollments before retrying")]
    CommitStateUncertain,
    #[error("change committed; the next enrollment command retries deleting the previous file")]
    CleanupPending,
}

impl From<Errno> for Error {
    fn from(value: Errno) -> Self {
        Self::Io(value.into())
    }
}

// A larger enrollment could be written but never read back.
const _: () = assert!(codec::MAX_BYTES <= howdy_next_files::MAX_RUNTIME_BYTES);

type Result<T> = std::result::Result<T, Error>;

#[derive(Debug)]
pub struct Store {
    dir: OwnedFd,
    owner: u32,
    #[cfg(test)]
    path: Option<std::path::PathBuf>,
    #[cfg(test)]
    hook: fn(&Self, &str, &str) -> io::Result<()>,
}

/// A confirmation is tied to the inspected inode, including when the data is damaged.
#[derive(Debug)]
pub struct Snapshot {
    user: UserName,
    file: File,
    info: Stat,
}

fn same_contents(a: &Stat, b: &Stat) -> bool {
    same_file(a, b)
        && a.st_size == b.st_size
        && a.st_mtime == b.st_mtime
        && a.st_mtime_nsec == b.st_mtime_nsec
        && a.st_mode == b.st_mode
        && a.st_uid == b.st_uid
        && a.st_nlink == b.st_nlink
}

impl Snapshot {
    fn check(&self, current: &Stat) -> Result<()> {
        if !same_contents(&self.info, current)
            || self.info.st_ctime != current.st_ctime
            || self.info.st_ctime_nsec != current.st_ctime_nsec
        {
            return Err(Error::Changed);
        }
        Ok(())
    }

    /// # Errors
    /// Rejects changed, oversized or invalid files, including zero bytes.
    pub fn entries(&self) -> Result<Vec<Entry>> {
        self.check(&fstat(&self.file)?)?;
        let size = usize::try_from(self.info.st_size)
            .ok()
            .filter(|&size| size <= codec::MAX_BYTES)
            .ok_or(codec::Error::Oversized)?;
        let mut bytes = vec![0; size];
        self.file.read_exact_at(&mut bytes, 0)?;
        self.check(&fstat(&self.file)?)?;
        Ok(codec::decode(&bytes)?)
    }
}

impl Store {
    /// Open the package-provisioned enrollment directory and finish interrupted transactions.
    ///
    /// # Errors
    /// Fails if the installation directory is missing, untrusted or inaccessible.
    pub fn installed() -> Result<Self> {
        let dir = openat(
            enrollment_directory()?,
            ".",
            OFlags::DIRECTORY | OFlags::RDONLY | OFlags::CLOEXEC,
            Mode::empty(),
        )?;
        let store = Self {
            dir,
            owner: 0,
            #[cfg(test)]
            path: None,
            #[cfg(test)]
            hook: |_, _, _| Ok(()),
        };
        drop(store.lock()?);
        Ok(store)
    }

    fn check_dir(&self) -> Result<()> {
        let current = enrollment_directory;
        #[cfg(test)]
        let current = || match &self.path {
            Some(path) => Ok(OwnedFd::from(File::open(path)?)),
            None => current(),
        };
        let dir = fstat(current()?)?;
        if !same_file(&dir, &fstat(&self.dir)?)
            || dir.st_uid != self.owner
            || dir.st_mode & 0o7077 != 0
        {
            return Err(Error::Changed);
        }
        Ok(())
    }

    /// Inspect before listing or requesting confirmation. Only a missing leaf is `None`.
    ///
    /// # Errors
    /// Rejects untrusted files, failed lookups and concurrent replacements.
    pub fn inspect(&self, user: &UserName) -> Result<Option<Snapshot>> {
        self.check_dir()?;
        self.snapshot(user, lookup_enrollment(&self.dir, user))
    }

    fn snapshot(&self, user: &UserName, opened: io::Result<OwnedFd>) -> Result<Option<Snapshot>> {
        let file = match opened {
            Ok(fd) => File::from(fd),
            Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(None),
            Err(e) => return Err(e.into()),
        };
        let info = fstat(&file)?;
        check_enrollment(&info, self.owner)?;
        let snapshot = Snapshot {
            user: user.clone(),
            file,
            info,
        };
        snapshot.check(&self.named(&user.filename())?)?;
        Ok(Some(snapshot))
    }

    fn named(&self, name: &str) -> Result<Stat> {
        match statat(&self.dir, name, AtFlags::SYMLINK_NOFOLLOW) {
            Ok(info) => Ok(info),
            Err(Errno::NOENT) => Err(Error::Changed),
            Err(e) => Err(e.into()),
        }
    }

    /// Append under the namespace lock, assigning the next unused ID.
    ///
    /// # Errors
    /// Never replaces invalid data. Reports uncertain commit and durability separately.
    pub fn append(
        &self,
        user: &UserName,
        label: Option<String>,
        unix_seconds: u64,
        embeddings: Vec<Embedding>,
        check_account: impl FnOnce() -> io::Result<()>,
    ) -> Result<u32> {
        let lock = self.lock()?;
        let old = self.snapshot(user, lookup_enrollment(&self.dir, user))?;
        let mut entries = old
            .as_ref()
            .map(Snapshot::entries)
            .transpose()?
            .unwrap_or_default();
        let id = match entries.iter().map(Entry::id).max() {
            None => 0,
            Some(n) => n.checked_add(1).ok_or(Error::IdExhausted)?,
        };
        let label = label.unwrap_or_else(|| format!("Model #{id}"));
        entries.push(Entry::new(id, label, unix_seconds, embeddings)?);
        self.write(
            &lock,
            user,
            old.as_ref(),
            &codec::encode(&entries)?,
            check_account,
        )?;
        Ok(id)
    }

    /// Remove an entry from exactly the file confirmed by the caller.
    ///
    /// # Errors
    /// Rejects stale confirmations, unknown IDs, invalid data and failed transactions.
    pub fn remove(&self, snapshot: &Snapshot, id: u32) -> Result<()> {
        let lock = self.lock()?;
        let mut entries = snapshot.entries()?;
        let index = entries
            .iter()
            .position(|entry| entry.id() == id)
            .ok_or(Error::Changed)?;
        entries.remove(index);
        if entries.is_empty() {
            self.delete(&lock, snapshot)
        } else {
            self.write(
                &lock,
                &snapshot.user,
                Some(snapshot),
                &codec::encode(&entries)?,
                || Ok(()),
            )
        }
    }

    /// Remove a confirmed file without decoding it, even if damaged or oversized.
    ///
    /// # Errors
    /// Rejects stale confirmations and reports failed or uncertain transactions.
    pub fn clear(&self, snapshot: &Snapshot) -> Result<()> {
        let lock = self.lock()?;
        self.delete(&lock, snapshot)
    }

    /// Take the writer lock and finish what an interrupted writer left behind.
    fn lock(&self) -> Result<lock::Lock> {
        self.check_dir()?;
        let held = lock::acquire(&self.dir, self.owner)?;
        self.check_dir()?;
        self.recover()?;
        Ok(held)
    }
}
