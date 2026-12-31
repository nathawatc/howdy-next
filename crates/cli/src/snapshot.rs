//! Publish one complete private JPEG in an existing directory, without replacing any entry.

use std::{
    ffi::OsString,
    fs::File,
    io,
    os::{fd::AsRawFd, unix::ffi::OsStrExt},
    path::{Component, Path, PathBuf},
};

use howdy_next_files::{same_file, thread_descriptors};
use image::{RgbImage, codecs::jpeg::JpegEncoder};
use rustix::{
    fd::OwnedFd,
    fs::{AtFlags, Mode, OFlags, fchmod, fstat, linkat, open, openat, statat},
    io::Errno,
};

use super::Result;

#[derive(Debug)]
pub struct Snapshot {
    directory: PathBuf,
    name: OsString,
    parent: File,
    stage: File,
    descriptors: OwnedFd,
}

impl Snapshot {
    pub fn save(self, frame: &RgbImage) -> Result<()> {
        self.save_with(frame, File::sync_all)
    }

    pub fn prepare(path: &Path) -> Result<Self> {
        let (directory, name) = snapshot_path(path)?;
        let parent = open_directory(&directory)?;
        match statat(&parent, name.as_os_str(), AtFlags::SYMLINK_NOFOLLOW) {
            Err(Errno::NOENT) => (),
            Ok(_) => return Err(Errno::EXIST.into()),
            Err(err) => return Err(err.into()),
        }
        let descriptors = thread_descriptors()?;
        let mode = Mode::RUSR | Mode::WUSR;
        let stage = File::from(openat(
            &parent,
            ".",
            OFlags::TMPFILE | OFlags::WRONLY | OFlags::CLOEXEC,
            mode,
        )?);
        fchmod(&stage, mode)?;
        Ok(Self {
            directory,
            name,
            parent,
            stage,
            descriptors,
        })
    }

    fn save_with(mut self, frame: &RgbImage, sync: impl Fn(&File) -> io::Result<()>) -> Result<()> {
        JpegEncoder::new(&mut self.stage).encode_image(frame)?;
        sync(&self.stage)?;
        let source = self.stage.as_raw_fd().to_string();
        let proc_stage = statat(&self.descriptors, source.as_str(), AtFlags::empty())?;
        if !same_file(&proc_stage, &fstat(&self.stage)?) {
            return Err("snapshot staging descriptor identity changed".into());
        }
        let live = open_directory(&self.directory)?;
        if !same_file(&fstat(&live)?, &fstat(&self.parent)?) {
            return Err("snapshot destination directory changed".into());
        }
        // Follow only the procfs source, and publish into the pinned directory.
        linkat(
            &self.descriptors,
            source.as_str(),
            &self.parent,
            self.name.as_os_str(),
            AtFlags::SYMLINK_FOLLOW,
        )?;
        // A sync failure after publication must not trigger rollback or retry.
        sync(&self.parent).map_err(|err| {
            io::Error::other(format!(
                "snapshot published at {}, but durability is uncertain: directory sync failed: {err}",
                self.directory.join(&self.name).display()
            ))
        })?;
        Ok(())
    }
}

fn snapshot_path(path: &Path) -> Result<(PathBuf, OsString)> {
    let text = path.to_str().ok_or("snapshot path must be UTF-8")?;
    if !path.is_absolute() {
        return Err("snapshot path must be absolute".into());
    }
    if text.chars().any(char::is_control)
        || text.ends_with('/')
        || text.ends_with("/.")
        || path.components().any(|part| part == Component::ParentDir)
    {
        return Err("invalid snapshot path".into());
    }
    let name = path.file_name().ok_or("missing snapshot filename")?;
    if !matches!(
        path.extension().map(OsStrExt::as_bytes),
        Some(b"jpg" | b"jpeg")
    ) {
        return Err("snapshot filename must end in .jpg or .jpeg".into());
    }
    let parent = path.parent().ok_or("missing snapshot parent")?;
    Ok((parent.to_path_buf(), name.to_os_string()))
}

fn open_directory(path: &Path) -> io::Result<File> {
    let flags = OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC;
    Ok(open(path, flags, Mode::empty())?.into())
}

#[cfg(test)]
mod tests {
    use super::*;
    use image::Rgb;
    use std::{
        fs,
        os::unix::fs::{PermissionsExt, symlink},
    };
    use tempfile::tempdir;

    fn frame() -> RgbImage {
        RgbImage::from_pixel(8, 8, Rgb([27, 83, 140]))
    }

    #[test]
    fn rejects_invalid_paths() {
        for path in [
            "",
            ".",
            "../image.jpg",
            "/x/../image.jpg",
            "image.jpg",
            "sub/image.jpg",
            "/image.jpg/",
            "/image.jpg/.",
            "/image\0.jpg",
            "/image\n.jpg",
            "/image.png",
        ] {
            assert!(snapshot_path(Path::new(path)).is_err(), "{path:?}");
        }
        let invalid = std::ffi::OsStr::from_bytes(b"/\xff.jpg");
        assert!(snapshot_path(Path::new(invalid)).is_err());
    }

    #[test]
    fn publishes_only_a_private_jpeg_and_reports_directory_sync_failure() {
        let dir = tempdir().unwrap();
        for (name, fail_sync) in [("image.jpg", false), ("�.jpeg", true)] {
            let path = dir.path().join(name);
            let shot = Snapshot::prepare(&path).unwrap();
            assert!(!path.exists());
            let result = shot.save_with(&frame(), |file| {
                if fail_sync && file.metadata()?.is_dir() {
                    assert!(path.exists());
                    Err(io::Error::other("injected directory sync error"))
                } else {
                    file.sync_all()
                }
            });
            if fail_sync {
                let message = result.unwrap_err().to_string();
                assert!(message.contains("durability is uncertain"));
                assert!(message.contains(path.to_str().unwrap()));
            } else {
                result.unwrap();
            }
            assert_eq!(
                fs::metadata(&path).unwrap().permissions().mode() & 0o7777,
                0o600
            );
            assert_eq!(
                image::open(path).unwrap().into_rgb8().dimensions(),
                frame().dimensions()
            );
        }
    }

    #[test]
    fn does_not_publish_on_encoding_or_file_sync_failure() {
        let dir = tempdir().unwrap();
        let path = dir.path().join("image.jpg");
        let shot = Snapshot::prepare(&path).unwrap();
        assert!(
            shot.save_with(&RgbImage::new(0, 0), |_| panic!("synced invalid image"))
                .is_err()
        );
        let shot = Snapshot::prepare(&path).unwrap();
        let error = shot
            .save_with(&frame(), |_| {
                Err(io::Error::other("injected file sync error"))
            })
            .unwrap_err();
        assert_eq!(error.to_string(), "injected file sync error");
        assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 0);
    }

    #[test]
    fn refuses_existing_and_racing_destinations_including_dangling_symlinks() {
        let dir = tempdir().unwrap();
        for (name, is_link) in [("regular.jpg", false), ("symlink.jpg", true)] {
            let path = dir.path().join(name);
            let shot = Snapshot::prepare(&path).unwrap();
            if is_link {
                symlink("missing", &path).unwrap();
            } else {
                fs::write(&path, b"original").unwrap();
            }
            assert_eq!(
                Snapshot::prepare(&path).unwrap_err().downcast_ref(),
                Some(&Errno::EXIST)
            );
            assert_eq!(
                shot.save_with(&frame(), File::sync_all)
                    .unwrap_err()
                    .downcast_ref(),
                Some(&Errno::EXIST)
            );
            if is_link {
                assert_eq!(fs::read_link(path).unwrap(), Path::new("missing"));
                assert!(!dir.path().join("missing").exists());
            } else {
                assert_eq!(fs::read(path).unwrap(), b"original");
            }
        }
    }

    #[test]
    fn refuses_a_replaced_parent() {
        let dir = tempdir().unwrap();
        let parent = dir.path().join("parent");
        let moved = dir.path().join("moved");
        let path = parent.join("image.jpg");
        fs::create_dir(&parent).unwrap();
        let shot = Snapshot::prepare(&path).unwrap();
        fs::rename(&parent, &moved).unwrap();
        fs::create_dir(&parent).unwrap();
        let error = shot.save_with(&frame(), File::sync_all).unwrap_err();
        assert_eq!(error.to_string(), "snapshot destination directory changed");
        for path in [parent, moved] {
            assert_eq!(fs::read_dir(path).unwrap().count(), 0);
        }
    }
}
