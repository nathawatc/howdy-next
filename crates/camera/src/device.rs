//! Open the configured camera node once, before any driver code runs.
//!
//! The opened device must match the node that the configured name pointed to. The name selects a
//! node, not a proven physical camera: a stale udev link or a copied hardware ID can name another.

use howdy_next_config::DevicePath;
use howdy_next_files::{thread_descriptors, trusted_directory};
use rustix::{
    fd::{AsRawFd, OwnedFd},
    fs::{self, FileType, Mode, OFlags, Stat},
};
use std::io;

pub fn open(device: &DevicePath) -> io::Result<OwnedFd> {
    let pin = resolve(device, trusted_directory)?;
    let fd = open_node(&pin)?;
    // Repeat the trusted walk, not a follow-stat through a possibly replaced alias.
    let current = resolve(device, trusted_directory)?;
    same_node(&fs::fstat(&pin)?, &fs::fstat(current)?)?;
    Ok(fd)
}

fn resolve(
    device: &DevicePath,
    directory: impl Fn(&[&str]) -> io::Result<OwnedFd>,
) -> io::Result<OwnedFd> {
    let path = device
        .as_path()
        .to_str()
        .ok_or(io::ErrorKind::InvalidInput)?;
    let (parent, leaf) = path.rsplit_once('/').ok_or(io::ErrorKind::InvalidInput)?;
    let dev = directory(&["dev"])?;
    let target;
    let node = if parent == "/dev" {
        leaf
    } else {
        let kind = parent
            .strip_prefix("/dev/v4l/")
            .ok_or(io::ErrorKind::InvalidInput)?;
        let dir = directory(&["dev", "v4l", kind])?;
        target = alias_node(&dir, leaf)?;
        &target
    };
    Ok(fs::openat(
        dev,
        node,
        OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?)
}

fn alias_node(dir: &OwnedFd, leaf: &str) -> io::Result<String> {
    let target = fs::readlinkat(dir, leaf, Vec::new())?;
    let value = target.to_str().map_err(|_| io::ErrorKind::InvalidData)?;
    // udev links are relative to /dev/v4l/by-{id,path}. Never traverse arbitrary link text.
    let node = value
        .strip_prefix("../../")
        .or_else(|| value.strip_prefix("/dev/"))
        .filter(|node| DevicePath::is_direct(&format!("/dev/{node}")))
        .ok_or_else(|| io::Error::other("expected a direct V4L2 alias target"))?;
    Ok(node.to_owned())
}

fn open_node(pin: &OwnedFd) -> io::Result<OwnedFd> {
    // Validate before invoking a driver, then open only the pinned device.
    let info = fs::fstat(pin)?;
    if !is_camera(&info) {
        return Err(io::Error::other("not a root-owned Linux video device"));
    }
    let fd = fs::openat(
        thread_descriptors()?,
        pin.as_raw_fd().to_string(),
        OFlags::RDWR | OFlags::CLOEXEC | OFlags::NONBLOCK | OFlags::NOCTTY,
        Mode::empty(),
    )?;
    same_node(&info, &fs::fstat(&fd)?)?;

    Ok(fd)
}

fn is_camera(info: &Stat) -> bool {
    FileType::from_raw_mode(info.st_mode) == FileType::CharacterDevice
        && fs::major(info.st_rdev) == 81
        && info.st_uid == 0
}

fn same_node(pin: &Stat, current: &Stat) -> io::Result<()> {
    if (pin.st_dev, pin.st_ino, pin.st_rdev, pin.st_uid)
        != (
            current.st_dev,
            current.st_ino,
            current.st_rdev,
            current.st_uid,
        )
    {
        return Err(io::Error::other("camera changed while opening"));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        fs::{self as disk, File},
        os::unix::fs::symlink,
    };

    #[test]
    fn only_root_owned_video_devices_are_cameras() {
        let mut camera = fs::stat("/dev/null").unwrap();
        camera.st_rdev = fs::makedev(81, 0);
        camera.st_uid = 0;
        assert!(is_camera(&camera));
        let reject = |change: fn(&mut Stat)| {
            let mut other = camera;
            change(&mut other);
            assert!(!is_camera(&other), "{other:?}");
        };
        reject(|info| info.st_uid = 1000);
        reject(|info| info.st_rdev = fs::makedev(1, 3));
        reject(|info| info.st_mode = FileType::BlockDevice.as_raw_mode());
    }

    #[test]
    fn aliases_only_name_direct_nodes() {
        let root = tempfile::tempdir().unwrap();
        let dir = OwnedFd::from(File::open(root.path()).unwrap());
        let link = root.path().join("camera");
        for target in ["../../video7", "/dev/video7"] {
            symlink(target, &link).unwrap();
            assert_eq!(alias_node(&dir, "camera").unwrap(), "video7");
            disk::remove_file(&link).unwrap();
        }
        for target in [
            "video7",
            "../../video01",
            "../../video7/../null",
            "/dev/null",
            "../../../dev/video7",
            "/dev/v4l/by-id/other",
            "/proc/self/fd/0",
        ] {
            symlink(target, &link).unwrap();
            assert!(alias_node(&dir, "camera").is_err(), "{target}");
            disk::remove_file(&link).unwrap();
        }
        assert!(alias_node(&dir, "camera").is_err());
    }

    #[test]
    fn alias_revalidation_rejects_a_changed_directory_or_link_chain() {
        let root = tempfile::tempdir().unwrap();
        let dev = root.path().join("dev");
        let directory = |components: &[&str]| {
            File::open(root.path().join(components.join("/"))).map(OwnedFd::from)
        };
        let aliases = dev.join("v4l/by-id");
        disk::create_dir_all(&aliases).unwrap();
        disk::write(dev.join("video1"), []).unwrap();
        disk::write(dev.join("video2"), []).unwrap();
        let link = aliases.join("cam");
        symlink("../../video1", &link).unwrap();
        let device = "/dev/v4l/by-id/cam".parse().unwrap();
        let pin = resolve(&device, directory).unwrap();
        disk::rename(&aliases, dev.join("old")).unwrap();
        disk::create_dir(&aliases).unwrap();
        symlink("../../video2", &link).unwrap();
        let current = resolve(&device, directory).unwrap();
        assert!(same_node(&fs::fstat(pin).unwrap(), &fs::fstat(current).unwrap()).is_err());
        disk::remove_file(&link).unwrap();
        symlink("../../video1", aliases.join("chain")).unwrap();
        symlink("chain", &link).unwrap();
        assert!(resolve(&device, directory).is_err());
    }

    #[test]
    fn reject_missing_regular_symlink_fifo_and_replaced_nodes_without_driver_access() {
        let root = tempfile::tempdir().unwrap();
        let dir = OwnedFd::from(File::open(root.path()).unwrap());
        let path = root.path().join("video0");
        let device = "/dev/video0".parse().unwrap();
        let check = || open_node(&resolve(&device, |_| dir.try_clone())?);
        assert_eq!(check().unwrap_err().kind(), io::ErrorKind::NotFound);
        disk::write(&path, b"not a camera").unwrap();
        assert!(check().is_err());
        let original = File::open(&path).unwrap();
        disk::remove_file(&path).unwrap();
        symlink("/dev/null", &path).unwrap();
        assert!(check().is_err());
        let link = fs::fstat(resolve(&device, |_| dir.try_clone()).unwrap()).unwrap();
        assert_eq!(FileType::from_raw_mode(link.st_mode), FileType::Symlink);
        // A character device of another driver.
        assert!(open_node(&File::open("/dev/null").unwrap().into()).is_err());
        disk::remove_file(&path).unwrap();
        fs::mkfifoat(&dir, "video0", Mode::RUSR).unwrap();
        assert!(check().is_err());
        let pinned = fs::fstat(original).unwrap();
        assert!(same_node(&pinned, &pinned).is_ok());
        assert!(
            same_node(
                &pinned,
                &fs::statat(&dir, "video0", fs::AtFlags::empty()).unwrap()
            )
            .is_err()
        );
    }
}
