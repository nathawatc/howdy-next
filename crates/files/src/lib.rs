//! Trusted, read-only access to the installation paths chosen at build time. No parser dependencies.
//!
//! Every file is checked through its open descriptor: owner, mode, link count and type. Writers must
//! replace files atomically. A reader notices a removed file and size or timestamp changes, not every
//! possible edit in place.
#![forbid(unsafe_code)]

mod user;

use std::{ffi::CStr, fs::File, io, os::unix::fs::FileExt};
pub use user::UserName;

use rustix::{
    fd::{AsFd, AsRawFd, BorrowedFd, OwnedFd},
    fs::{CWD, FileType, Mode, OFlags, Stat, fcntl_getfl, fstat, openat},
    io::{FdFlags, fcntl_getfd},
};

const ROOT_UID: u32 = 0;
/// Largest configuration or enrollment file that is read.
pub const MAX_RUNTIME_BYTES: usize = 1024 * 1024;

// build.rs validates and documents these paths.
/// Every install path with its name in `build.rs`.
pub const LAYOUT: [(&str, &str); 15] = include!(concat!(env!("OUT_DIR"), "/layout.rs"));
const MODELS_DIR: &str = env!("HOWDY_NEXT_INSTALL_modelsdir");
pub const USER_MODELS_DIR: &str = env!("HOWDY_NEXT_INSTALL_usermodelsdir");
pub const LOCALE_DIR: &CStr = terminated(concat!(env!("HOWDY_NEXT_INSTALL_localedir"), "\0"));
pub const AUTH_HELPER: &CStr = terminated(concat!(env!("HOWDY_NEXT_INSTALL_authhelper"), "\0"));
pub const COMPARE: &CStr = terminated(concat!(
    env!("HOWDY_NEXT_INSTALL_libexecdir"),
    "/howdy-next/howdy-next-compare\0"
));

const fn terminated(path: &'static str) -> &'static CStr {
    match CStr::from_bytes_with_nul(path.as_bytes()) {
        Ok(path) => path,
        Err(_) => panic!("expected one trailing NUL"),
    }
}

fn installed_directory(path: &str) -> io::Result<OwnedFd> {
    trusted_directory(&path.split('/').skip(1).collect::<Vec<_>>())
}

/// Keep long-lived internal descriptors out of a PAM host's standard streams.
///
/// # Errors
/// Fails if a low-numbered descriptor cannot be relocated with close-on-exec.
pub fn above_stdio(fd: OwnedFd) -> io::Result<OwnedFd> {
    if fd.as_raw_fd() < 3 {
        return Ok(rustix::io::fcntl_dupfd_cloexec(fd, 3)?);
    }
    Ok(fd)
}

/// Whether both describe the same inode. Its contents and metadata may still differ.
#[must_use]
pub fn same_file(a: &Stat, b: &Stat) -> bool {
    (a.st_dev, a.st_ino) == (b.st_dev, b.st_ino)
}

/// Pin a root-owned directory by walking single components from `/`.
///
/// # Errors
/// Rejects missing, symlinked, untrusted or malformed components.
pub fn trusted_directory(components: &[&str]) -> io::Result<OwnedFd> {
    let mut dir = open_directory(CWD, "/", ROOT_UID)?;
    for component in components {
        check_component(component)?;
        dir = open_directory(&dir, component, ROOT_UID)?;
    }
    Ok(dir)
}

#[derive(Debug)]
pub struct ModelDirectory(OwnedFd);

impl ModelDirectory {
    /// # Errors
    /// Rejects missing, symlinked or untrusted installation directories.
    pub fn open() -> io::Result<Self> {
        installed_directory(MODELS_DIR).map(Self)
    }

    /// # Errors
    /// Requires a single filename and a trusted regular file of the exact pinned size.
    pub fn read(&self, manifest: (&str, usize)) -> io::Result<Vec<u8>> {
        read_model(&self.0, manifest, ROOT_UID)
            .map_err(|err| io::Error::new(err.kind(), format!("{}: {err}", manifest.0)))
    }
}

#[derive(Debug)]
pub struct ConfigFile(File);

impl ConfigFile {
    pub const PATH: &str = concat!(env!("HOWDY_NEXT_INSTALL_configdir"), "/config.toml");

    /// # Errors
    /// Requires a trusted config file. Retries only concurrent unlink during verification.
    pub fn open() -> io::Result<Self> {
        let (dir, name) = Self::PATH
            .rsplit_once('/')
            .ok_or(io::ErrorKind::InvalidInput)?;
        let dir = installed_directory(dir)?;
        open_config(|| open_leaf(&dir, name), ROOT_UID).map(Self)
    }

    /// # Errors
    /// Rejects untrusted or non-read-only descriptors received from the runtime channel.
    pub fn adopt(fd: OwnedFd) -> io::Result<Self> {
        adopt(fd, ROOT_UID, Kind::Config).map(Self)
    }

    /// # Errors
    /// Rejects oversized or untrusted files. The parser decides whether the text is usable.
    pub fn read(&self) -> io::Result<Vec<u8>> {
        read_bounded(&self.0, ROOT_UID, Kind::Config)
    }
}

impl AsFd for ConfigFile {
    fn as_fd(&self) -> BorrowedFd<'_> {
        self.0.as_fd()
    }
}

/// Pin the installed enrollment namespace for readers and writers.
///
/// # Errors
/// Rejects missing, symlinked, untrusted or non-private directories.
pub fn enrollment_directory() -> io::Result<OwnedFd> {
    let dir = installed_directory(USER_MODELS_DIR)?;
    check_private_directory(&fstat(&dir)?, ROOT_UID, "user-models")?;
    Ok(dir)
}

fn check_private_directory(info: &Stat, owner: u32, name: &str) -> io::Result<()> {
    if info.st_uid != owner || info.st_mode & 0o7077 != 0 {
        return Err(io::Error::new(
            io::ErrorKind::PermissionDenied,
            format!("{name}: expected owner UID {owner} and private mode 0700"),
        ));
    }
    Ok(())
}

pub const WRITER_LOCK: &str = ".writers.lock";

/// # Errors
/// Requires the provisioned private namespace lock, never a replacement inode.
pub fn check_writer_lock(dir: &OwnedFd, fd: &OwnedFd, owner: u32) -> io::Result<()> {
    let named = rustix::fs::statat(dir, WRITER_LOCK, rustix::fs::AtFlags::SYMLINK_NOFOLLOW)?;
    let held = fstat(fd)?;
    if !same_file(&named, &held) {
        return Err(rustix::io::Errno::STALE.into());
    }
    check_enrollment(&held, owner)?;
    if held.st_mode & 0o7777 != 0o600 {
        return Err(io::Error::new(
            io::ErrorKind::PermissionDenied,
            "expected mode 0600 on .writers.lock",
        ));
    }
    Ok(())
}

/// Pin an enrollment. The caller still checks ownership, mode and contents.
///
/// Readers must not take the writer lock: the caller of a setuid program can stop it at any time, and
/// a stopped reader would block every writer. A removal that fails can therefore look like absence
/// until it is undone.
///
/// # Errors
/// Rejects non-regular entries and descriptor identity changes. Absence is `NotFound`.
pub fn lookup_enrollment(dir: &OwnedFd, user: &UserName) -> io::Result<OwnedFd> {
    let name = user.filename();
    let fd = open_leaf(dir, &name)?;
    check_named(dir, &name, &fd)?;
    Ok(fd)
}

fn check_named(dir: &OwnedFd, name: &str, fd: &OwnedFd) -> io::Result<()> {
    let info = fstat(fd)?;
    let named = rustix::fs::statat(dir, name, rustix::fs::AtFlags::SYMLINK_NOFOLLOW)
        .map_err(io::Error::other)?;
    if !same_file(&info, &named) {
        return Err(io::Error::other("enrollment replaced while opening"));
    }
    Ok(())
}

#[derive(Debug)]
pub struct EnrollmentFile(File);

impl EnrollmentFile {
    /// # Errors
    /// Missing storage returns `NotFound`; damaged or insecure storage is never absence.
    pub fn open(user: &UserName) -> io::Result<Self> {
        Self::adopt(lookup_enrollment(&enrollment_directory()?, user)?)
    }

    /// # Errors
    /// Requires a nonempty, private, root-owned read-only file descriptor.
    pub fn adopt(fd: OwnedFd) -> io::Result<Self> {
        adopt(fd, ROOT_UID, Kind::Enrollment).map(Self)
    }

    /// # Errors
    /// Rejects empty, insecure or oversized enrollment data.
    pub fn read(&self) -> io::Result<Vec<u8>> {
        read_bounded(&self.0, ROOT_UID, Kind::Enrollment)
    }
}

impl AsFd for EnrollmentFile {
    fn as_fd(&self) -> BorrowedFd<'_> {
        self.0.as_fd()
    }
}

#[derive(Clone, Copy)]
enum Kind {
    Config,
    Enrollment,
    Model,
}

fn open_config(mut open: impl FnMut() -> io::Result<OwnedFd>, owner: u32) -> io::Result<File> {
    for _ in 0..=4 {
        let fd = open()?;
        let info = inspect(&fd, owner, Kind::Config)?;
        if info.st_nlink == 0 {
            continue;
        }
        single_link(&info)?;
        return Ok(above_stdio(fd)?.into());
    }
    Err(io::Error::other(
        "configuration repeatedly replaced during open",
    ))
}

fn open_directory(parent: impl AsFd, component: &str, owner: u32) -> io::Result<OwnedFd> {
    let dir = openat(
        parent,
        component,
        OFlags::PATH | OFlags::DIRECTORY | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    check_trust(&fstat(&dir)?, owner, component)?;
    Ok(dir)
}

fn check_trust(info: &Stat, owner: u32, name: &str) -> io::Result<()> {
    if info.st_uid != owner || info.st_mode & 0o022 != 0 {
        return Err(io::Error::new(
            io::ErrorKind::PermissionDenied,
            format!("{name}: expected owner UID {owner} and no group or other writes"),
        ));
    }
    Ok(())
}

fn check_component(name: &str) -> io::Result<()> {
    if matches!(name, "" | "." | "..") || name.contains(['/', '\0']) {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    Ok(())
}

fn open_leaf(dir: &OwnedFd, name: &str) -> io::Result<OwnedFd> {
    check_component(name)?;
    // O_PATH pins the leaf without invoking a device driver or waiting on a FIFO.
    let pin = openat(
        dir,
        name,
        OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let pinned = fstat(&pin)?;
    if FileType::from_raw_mode(pinned.st_mode) != FileType::RegularFile {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "expected a regular file",
        ));
    }
    let fd = reopen(
        &pin,
        OFlags::RDONLY | OFlags::CLOEXEC | OFlags::NONBLOCK | OFlags::NOCTTY,
    )
    .map_err(|err| io::Error::other(format!("cannot read pinned file: {err}")))?;
    let opened = fstat(&fd)?;
    if !same_file(&pinned, &opened) {
        return Err(io::Error::other("pinned file identity changed"));
    }
    Ok(fd)
}

/// Open the inode that an `O_PATH` descriptor pins, without following its path again.
///
/// # Errors
/// Fails if procfs is unavailable or the inode cannot be opened with `flags`.
pub fn reopen(pin: &OwnedFd, flags: OFlags) -> io::Result<OwnedFd> {
    let descriptors = thread_descriptors()?;
    let number = pin.as_raw_fd().to_string();
    Ok(openat(descriptors, number, flags, Mode::empty())?)
}

/// Pin the calling task's descriptor directory for reopening a held inode.
///
/// # Errors
/// Fails if the task's procfs descriptor directory is unavailable or untrusted.
pub fn thread_descriptors() -> io::Result<OwnedFd> {
    // A PAM caller need not share its descriptor table with the thread-group leader.
    let proc = openat(
        CWD,
        "/proc/thread-self/fd",
        OFlags::DIRECTORY | OFlags::PATH | OFlags::CLOEXEC | OFlags::NOFOLLOW,
        Mode::empty(),
    )
    .map_err(|err| io::Error::other(format!("cannot access procfs descriptors: {err}")))?;
    if rustix::fs::fstatfs(&proc)?.f_type != rustix::fs::PROC_SUPER_MAGIC {
        return Err(io::Error::other("expected procfs descriptor directory"));
    }
    Ok(proc)
}

fn inspect(fd: impl AsFd, owner: u32, kind: Kind) -> io::Result<Stat> {
    if !fcntl_getfd(&fd)?.contains(FdFlags::CLOEXEC)
        || fcntl_getfl(&fd)?.intersects(OFlags::ACCMODE | OFlags::PATH)
    {
        return Err(io::Error::new(
            io::ErrorKind::PermissionDenied,
            "expected read-only close-on-exec file",
        ));
    }
    let info = fstat(&fd)?;
    if matches!(kind, Kind::Enrollment) {
        check_enrollment(&info, owner)?;
        if info.st_size == 0 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "empty enrollment file",
            ));
        }
    } else {
        check_regular(&info, owner)?;
    }
    Ok(info)
}

fn check_regular(info: &Stat, owner: u32) -> io::Result<()> {
    if FileType::from_raw_mode(info.st_mode) != FileType::RegularFile {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "not a regular file",
        ));
    }
    check_trust(info, owner, "runtime file")
}

/// Validate a pinned enrollment inode, independently of whether it is decodable.
///
/// # Errors
/// Rejects unexpected type, ownership, extra links or non-private mode.
pub fn check_enrollment(info: &Stat, owner: u32) -> io::Result<()> {
    check_regular(info, owner)?;
    single_link(info)?;
    if info.st_mode & 0o7177 != 0 {
        return Err(io::Error::new(
            io::ErrorKind::PermissionDenied,
            "enrollment file must be private",
        ));
    }
    Ok(())
}

fn single_link(info: &Stat) -> io::Result<()> {
    if info.st_nlink != 1 {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "expected exactly one link",
        ));
    }
    Ok(())
}

fn verify(fd: impl AsFd, owner: u32, kind: Kind) -> io::Result<Stat> {
    let info = inspect(fd, owner, kind)?;
    single_link(&info)?;
    Ok(info)
}

fn adopt(fd: OwnedFd, owner: u32, kind: Kind) -> io::Result<File> {
    verify(&fd, owner, kind)?;
    Ok(above_stdio(fd)?.into())
}

fn read_bounded(file: &File, owner: u32, kind: Kind) -> io::Result<Vec<u8>> {
    let info = verify(file, owner, kind)?;
    let size = usize::try_from(info.st_size)
        .ok()
        .filter(|&size| size <= MAX_RUNTIME_BYTES)
        .ok_or_else(|| {
            io::Error::new(
                io::ErrorKind::InvalidData,
                "runtime file exceeds size limit",
            )
        })?;
    read_verified(file, &info, size, owner, kind)
}

fn read_verified(
    file: &File,
    info: &Stat,
    size: usize,
    owner: u32,
    kind: Kind,
) -> io::Result<Vec<u8>> {
    let bytes = read_exact(file, size)?;
    let after = verify(file, owner, kind)?;
    if info.st_size != after.st_size
        || info.st_ctime != after.st_ctime
        || info.st_ctime_nsec != after.st_ctime_nsec
    {
        return Err(io::Error::other("runtime file changed during read"));
    }
    Ok(bytes)
}

fn read_model(dir: &OwnedFd, (name, size): (&str, usize), owner: u32) -> io::Result<Vec<u8>> {
    if !(1..=64 * 1024 * 1024).contains(&size) {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    let fd = open_leaf(dir, name)?;
    let info = verify(&fd, owner, Kind::Model)?;
    if u64::try_from(info.st_size) != Ok(size as u64) {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!("expected exactly {size} bytes"),
        ));
    }
    read_verified(&File::from(fd), &info, size, owner, Kind::Model)
}

fn read_exact(file: &File, size: usize) -> io::Result<Vec<u8>> {
    let mut bytes = Vec::new();
    bytes.try_reserve_exact(size).map_err(io::Error::other)?;
    bytes.resize(size, 0);
    file.read_exact_at(&mut bytes, 0)?;
    // Probe for growth after fstat without following the file's current offset or size.
    match file.read_exact_at(&mut [0], size as u64) {
        Err(err) if err.kind() == io::ErrorKind::UnexpectedEof => Ok(bytes),
        Err(err) => Err(err),
        Ok(()) => Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "file grew during read",
        )),
    }
}

#[cfg(test)]
mod install_path;
#[cfg(test)]
mod tests {
    use super::*;
    use rustix::fs::mkfifoat;
    use std::{
        fs,
        io::{Seek, SeekFrom},
        os::unix::fs::{PermissionsExt, symlink},
    };

    const MODEL: (&str, usize) = ("model.onnx", 3);

    #[test]
    fn readers_ignore_the_writer_lock_and_unfinished_changes() {
        let temp = tempfile::tempdir().unwrap();
        let dir = OwnedFd::from(File::open(temp.path()).unwrap());
        let user = &"alice".parse::<UserName>().unwrap();
        let target = temp.path().join(user.filename());
        let pending = temp.path().join(user.pending_removal());
        let open = || lookup_enrollment(&dir, user);
        // Without a lock file, any attempt to use it would fail in another way.
        assert_eq!(open().unwrap_err().kind(), io::ErrorKind::NotFound);
        fs::write(&target, b"pinned").unwrap();
        let pinned = open().unwrap();
        // Files left by an interrupted writer neither block nor replace the enrollment.
        fs::write(temp.path().join(user.pending_write()), b"stage").unwrap();
        open().unwrap();
        fs::rename(&target, &pending).unwrap();
        assert_eq!(open().unwrap_err().kind(), io::ErrorKind::NotFound);
        // A change after the open is never absence.
        let error = check_named(&dir, &user.filename(), &pinned).unwrap_err();
        assert_ne!(error.kind(), io::ErrorKind::NotFound);
        // Another file under the same name is not the one that was opened.
        fs::write(&target, b"other").unwrap();
        let error = check_named(&dir, &user.filename(), &pinned).unwrap_err();
        assert_ne!(error.kind(), io::ErrorKind::NotFound);
    }

    #[test]
    fn enrollment_directory_privacy_rejects_group_other_and_special_bits() {
        let temp = tempfile::tempdir().unwrap();
        let dir = OwnedFd::from(File::open(temp.path()).unwrap());
        let owner = fstat(&dir).unwrap().st_uid;
        fs::set_permissions(temp.path(), fs::Permissions::from_mode(0o700)).unwrap();
        check_private_directory(&fstat(&dir).unwrap(), owner, "user-models").unwrap();
        assert_eq!(
            check_private_directory(&fstat(&dir).unwrap(), owner ^ 1, "user-models")
                .unwrap_err()
                .kind(),
            io::ErrorKind::PermissionDenied
        );
        for mode in [0o750, 0o701, 0o755, 0o720, 0o2700] {
            fs::set_permissions(temp.path(), fs::Permissions::from_mode(mode)).unwrap();
            assert_eq!(
                check_private_directory(&fstat(&dir).unwrap(), owner, "user-models")
                    .unwrap_err()
                    .kind(),
                io::ErrorKind::PermissionDenied,
                "mode {mode:#o}"
            );
        }
    }

    #[test]
    fn reopen_uses_the_calling_tasks_descriptor_directory() {
        use std::os::unix::fs::MetadataExt;
        std::thread::spawn(|| {
            let task = fs::read_link("/proc/thread-self").unwrap();
            let expected =
                fs::metadata(std::path::Path::new("/proc").join(task).join("fd")).unwrap();
            let actual = fstat(thread_descriptors().unwrap()).unwrap();
            assert_eq!(
                (actual.st_dev, actual.st_ino),
                (expected.dev(), expected.ino())
            );
            assert_ne!(actual.st_ino, fs::metadata("/proc/self/fd").unwrap().ino());
        })
        .join()
        .unwrap();
    }

    #[test]
    fn leaf_names_never_escape_the_pinned_directory() {
        let temp = tempfile::tempdir().unwrap();
        let dir = OwnedFd::from(File::open(temp.path()).unwrap());
        for name in [
            "", ".", "..", "tail/", "file/.", "a/b", "../x", "/x", "x\0y",
        ] {
            assert_eq!(
                trusted_directory(&[name]).unwrap_err().kind(),
                io::ErrorKind::InvalidInput
            );
            assert_eq!(
                open_leaf(&dir, name).unwrap_err().kind(),
                io::ErrorKind::InvalidInput
            );
        }
        for size in [0, usize::MAX] {
            assert_eq!(
                read_model(&dir, ("ignored", size), 0).unwrap_err().kind(),
                io::ErrorKind::InvalidInput
            );
        }
    }

    #[test]
    fn config_retries_only_unlinked_descriptors_and_stops_after_four_reopens() {
        let temp = tempfile::tempdir().unwrap();
        let dir = OwnedFd::from(File::open(temp.path()).unwrap());
        let owner = fstat(&dir).unwrap().st_uid;
        let path = temp.path().join("config.toml");
        for replacements in [1, 4, 5] {
            fs::write(&path, b"old").unwrap();
            fs::set_permissions(&path, fs::Permissions::from_mode(0o600)).unwrap();
            let mut attempts = 0;
            let result = open_config(
                || {
                    let fd = open_leaf(&dir, "config.toml")?;
                    attempts += 1;
                    if attempts <= replacements {
                        let next = temp.path().join("new");
                        fs::write(&next, b"new")?;
                        fs::set_permissions(&next, fs::Permissions::from_mode(0o600))?;
                        fs::rename(next, &path)?;
                    }
                    Ok(fd)
                },
                owner,
            );
            assert_eq!(attempts, (replacements + 1).min(5));
            if replacements == 5 {
                assert!(result.is_err());
            } else {
                assert_eq!(
                    read_bounded(&result.unwrap(), owner, Kind::Config).unwrap(),
                    b"new"
                );
            }
        }
        fs::hard_link(&path, temp.path().join("alias")).unwrap();
        let mut attempts = 0;
        assert!(
            open_config(
                || {
                    attempts += 1;
                    open_leaf(&dir, "config.toml")
                },
                owner
            )
            .is_err()
        );
        assert_eq!(attempts, 1);
        fs::remove_file(temp.path().join("alias")).unwrap();

        // Insecure replacement (0666, symlink, FIFO) during retry fails immediately.
        for kind in ["mode", "symlink", "fifo"] {
            let _ = fs::remove_file(&path);
            fs::write(&path, b"old").unwrap();
            fs::set_permissions(&path, fs::Permissions::from_mode(0o600)).unwrap();
            let mut attempts = 0;
            let result = open_config(
                || {
                    let fd = open_leaf(&dir, "config.toml")?;
                    attempts += 1;
                    if attempts == 1 {
                        fs::remove_file(&path)?;
                        match kind {
                            "mode" => {
                                fs::write(&path, b"bad")?;
                                fs::set_permissions(&path, fs::Permissions::from_mode(0o666))?;
                            }
                            "symlink" => symlink("target", &path)?,
                            "fifo" => mkfifoat(&dir, "config.toml", Mode::RUSR | Mode::WUSR)?,
                            _ => unreachable!(),
                        }
                    }
                    Ok(fd)
                },
                owner,
            );
            assert!(result.is_err(), "accepted insecure {kind} during retry");
            assert_eq!(attempts, if kind == "mode" { 2 } else { 1 });
        }
    }

    #[test]
    fn inherited_files_must_be_read_only_private_and_still_linked() {
        let temp = tempfile::tempdir().unwrap();
        let dir = OwnedFd::from(File::open(temp.path()).unwrap());
        let owner = fstat(&dir).unwrap().st_uid;
        let path = temp.path().join("data");
        fs::write(&path, b"bytes").unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o600)).unwrap();
        let mut file = File::from(open_leaf(&dir, "data").unwrap());
        file.seek(SeekFrom::Start(3)).unwrap();
        for role in [Kind::Config, Kind::Enrollment] {
            assert_eq!(read_bounded(&file, owner, role).unwrap(), b"bytes");
            assert_eq!(file.stream_position().unwrap(), 3);

            assert!(verify(&file, owner ^ 1, role).is_err());
            assert!(verify(&dir, owner, role).is_err());
            for flags in [OFlags::WRONLY, OFlags::RDWR, OFlags::PATH] {
                let bad = openat(&dir, "data", flags | OFlags::CLOEXEC, Mode::empty()).unwrap();
                assert!(verify(&bad, owner, role).is_err());
            }
            let bad = file.try_clone().unwrap();
            rustix::io::fcntl_setfd(&bad, FdFlags::empty()).unwrap();
            assert!(verify(&bad, owner, role).is_err());
        }
        for mode in [0o640, 0o604, 0o700, 0o4600] {
            fs::set_permissions(&path, fs::Permissions::from_mode(mode)).unwrap();
            assert!(verify(&file, owner, Kind::Config).is_ok());
            assert!(verify(&file, owner, Kind::Enrollment).is_err());
        }
        fs::set_permissions(&path, fs::Permissions::from_mode(0o600)).unwrap();
        fs::write(&path, b"").unwrap();
        assert!(verify(&file, owner, Kind::Config).is_ok());
        assert!(verify(&file, owner, Kind::Enrollment).is_err());
        fs::write(&path, b"bytes").unwrap();
        fs::remove_file(&path).unwrap();
        for role in [Kind::Config, Kind::Enrollment] {
            assert!(read_bounded(&file, owner, role).is_err());
        }
    }

    #[test]
    fn adoption_rejects_unsafe_files_and_releases_the_open_description() {
        use rustix::fs::{
            FlockOperation::{NonBlockingLockExclusive, NonBlockingLockShared},
            flock,
        };
        let temp = tempfile::tempdir().unwrap();
        let dir = OwnedFd::from(File::open(temp.path()).unwrap());
        let owner = fstat(&dir).unwrap().st_uid;
        let path = temp.path().join("data");
        let alias = temp.path().join("alias");
        fs::write(&path, b"data").unwrap();
        mkfifoat(&dir, "fifo", Mode::RUSR | Mode::WUSR).unwrap();
        for role in [Kind::Config, Kind::Enrollment] {
            let fifo = openat(
                &dir,
                "fifo",
                OFlags::RDONLY | OFlags::NONBLOCK | OFlags::CLOEXEC,
                Mode::empty(),
            )
            .unwrap();
            assert_eq!(
                adopt(fifo, owner, role).unwrap_err().kind(),
                io::ErrorKind::InvalidData
            );
            assert_eq!(
                openat(
                    &dir,
                    "fifo",
                    OFlags::WRONLY | OFlags::NONBLOCK | OFlags::CLOEXEC,
                    Mode::empty()
                )
                .unwrap_err(),
                rustix::io::Errno::NXIO
            );
            for (mode, expected) in [
                (0o620, io::ErrorKind::PermissionDenied),
                (0o602, io::ErrorKind::PermissionDenied),
                (0o600, io::ErrorKind::InvalidData),
            ] {
                fs::set_permissions(&path, fs::Permissions::from_mode(mode)).unwrap();
                if mode == 0o600 {
                    fs::hard_link(&path, &alias).unwrap();
                }
                let fd = open_leaf(&dir, "data").unwrap();
                flock(&fd, NonBlockingLockShared).unwrap();
                assert_eq!(adopt(fd, owner, role).unwrap_err().kind(), expected);
                // A leaked description would still own a conflicting shared lock.
                let probe = File::options().write(true).open(&path).unwrap();
                flock(probe, NonBlockingLockExclusive).unwrap();
                if mode == 0o600 {
                    fs::remove_file(&alias).unwrap();
                }
            }
            let fd = open_leaf(&dir, "data").unwrap();
            let original = fd.as_raw_fd();
            assert_eq!(adopt(fd, owner, role).unwrap().as_raw_fd(), original);
        }
    }

    #[test]
    fn runtime_size_ceiling_precedes_allocation() {
        let temp = tempfile::NamedTempFile::new().unwrap();
        let owner = fstat(&temp).unwrap().st_uid;
        let file = File::open(temp.path()).unwrap();
        for role in [Kind::Config, Kind::Enrollment] {
            temp.as_file().set_len(MAX_RUNTIME_BYTES as u64).unwrap();
            assert_eq!(
                read_bounded(&file, owner, role).unwrap().len(),
                MAX_RUNTIME_BYTES
            );
            temp.as_file()
                .set_len(MAX_RUNTIME_BYTES as u64 + 1)
                .unwrap();
            assert_eq!(
                read_bounded(&file, owner, role).unwrap_err().kind(),
                io::ErrorKind::InvalidData
            );
        }
    }

    #[test]
    fn a_change_during_the_read_discards_the_bytes() {
        let temp = tempfile::NamedTempFile::new().unwrap();
        fs::write(temp.path(), b"abc").unwrap();
        let file = File::open(temp.path()).unwrap();
        let info = fstat(&file).unwrap();
        let read = |info: &Stat, owner| read_verified(&file, info, 3, owner, Kind::Config);
        assert_eq!(read(&info, info.st_uid).unwrap(), b"abc");
        assert!(read(&info, info.st_uid ^ 1).is_err());
        let changes: [fn(&mut Stat); 3] = [
            |before| before.st_size += 1,
            |before| before.st_ctime -= 1,
            |before| before.st_ctime_nsec ^= 1,
        ];
        for change in changes {
            let mut before = info;
            change(&mut before);
            assert!(read(&before, info.st_uid).is_err());
        }
    }

    #[test]
    fn directory_walk_rejects_wrong_owner_writable_components_and_symlinks() {
        let temp = tempfile::tempdir().unwrap();
        let parent = File::open(temp.path()).unwrap();
        let owner = fstat(&parent).unwrap().st_uid;
        let child = temp.path().join("models");
        fs::create_dir(&child).unwrap();
        fs::set_permissions(&child, fs::Permissions::from_mode(0o711)).unwrap();
        assert!(
            fcntl_getfl(open_directory(&parent, "models", owner).unwrap())
                .unwrap()
                .contains(OFlags::PATH)
        );
        assert!(open_directory(&parent, "models", owner).is_ok());
        assert_eq!(
            open_directory(&parent, "models", owner ^ 1)
                .unwrap_err()
                .kind(),
            io::ErrorKind::PermissionDenied
        );
        symlink("models", temp.path().join("alias")).unwrap();
        assert!(open_directory(&parent, "alias", owner).is_err());
        for mode in [0o720, 0o702] {
            fs::set_permissions(&child, fs::Permissions::from_mode(mode)).unwrap();
            assert_eq!(
                open_directory(&parent, "models", owner).unwrap_err().kind(),
                io::ErrorKind::PermissionDenied
            );
        }
    }

    #[test]
    fn every_parent_directory_must_be_trusted() {
        // /tmp belongs to root but is writable by all, so nothing below it can be trusted.
        assert_eq!(
            trusted_directory(&["tmp", "missing"]).unwrap_err().kind(),
            io::ErrorKind::PermissionDenied
        );
    }

    #[test]
    fn model_lookup_stays_relative_to_the_pinned_directory() {
        let temp = tempfile::tempdir().unwrap();
        let parent = File::open(temp.path()).unwrap();
        let owner = fstat(&parent).unwrap().st_uid;
        let models = temp.path().join("models");
        fs::create_dir(&models).unwrap();
        fs::set_permissions(&models, fs::Permissions::from_mode(0o700)).unwrap();
        fs::write(models.join(MODEL.0), b"abc").unwrap();
        fs::set_permissions(models.join(MODEL.0), fs::Permissions::from_mode(0o600)).unwrap();
        let dir = open_directory(&parent, "models", owner).unwrap();

        fs::rename(&models, temp.path().join("old")).unwrap();
        fs::create_dir(&models).unwrap();
        fs::write(models.join(MODEL.0), b"xyz").unwrap();
        assert_eq!(read_model(&dir, MODEL, owner).unwrap(), b"abc");
    }

    #[test]
    fn model_rejects_bad_metadata_and_file_types() {
        let temp = tempfile::tempdir().unwrap();
        let dir = OwnedFd::from(File::open(temp.path()).unwrap());
        let owner = fstat(&dir).unwrap().st_uid;
        let path = temp.path().join(MODEL.0);
        let error = || read_model(&dir, MODEL, owner).unwrap_err().kind();
        assert_eq!(error(), io::ErrorKind::NotFound);
        fs::write(&path, b"abc").unwrap();
        for mode in [0o620, 0o602] {
            fs::set_permissions(&path, fs::Permissions::from_mode(mode)).unwrap();
            assert_eq!(error(), io::ErrorKind::PermissionDenied);
        }
        fs::set_permissions(&path, fs::Permissions::from_mode(0o600)).unwrap();
        assert_eq!(
            read_model(&dir, MODEL, owner ^ 1).unwrap_err().kind(),
            io::ErrorKind::PermissionDenied
        );
        let alias = temp.path().join("alias");
        fs::hard_link(&path, &alias).unwrap();
        assert_eq!(error(), io::ErrorKind::InvalidData);
        fs::remove_file(&alias).unwrap();
        for bytes in [b"".as_slice(), b"ab", b"abcd"] {
            fs::write(&path, bytes).unwrap();
            assert_eq!(error(), io::ErrorKind::InvalidData);
        }
        fs::rename(&path, &alias).unwrap();
        fs::write(&alias, b"abc").unwrap();
        symlink(&alias, &path).unwrap();
        assert!(read_model(&dir, MODEL, owner).is_err());
        fs::remove_file(&path).unwrap();
        mkfifoat(&dir, MODEL.0, Mode::RUSR | Mode::WUSR).unwrap();
        assert_eq!(error(), io::ErrorKind::InvalidData);
    }

    #[test]
    fn positional_read_detects_size_changes_and_preserves_offset() {
        let mut file = tempfile::tempfile().unwrap();
        file.set_len(3).unwrap();
        file.seek(SeekFrom::Start(1)).unwrap();
        assert_eq!(read_exact(&file, 3).unwrap(), [0; 3]);
        assert_eq!(file.stream_position().unwrap(), 1);

        // Exercise size changes that occur after the metadata check.
        for (length, kind) in [
            (2, io::ErrorKind::UnexpectedEof),
            (4, io::ErrorKind::InvalidData),
        ] {
            file.set_len(length).unwrap();
            assert_eq!(read_exact(&file, 3).unwrap_err().kind(), kind);
        }
    }
}
