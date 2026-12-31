//! Copy target/dist into the system, or remove the copies again.
//!
//! The staging directory must belong to the installing user alone: nothing here protects against
//! another process that renames its directories meanwhile.
//!
//! `install` checks every destination and an existing configuration before the first change.
//! `uninstall` keeps the configuration and enrollments, and refuses while a PAM service names the
//! module.

use crate::{COMPLETE, File, Result as BoxResult, path, polkit_directory};
use howdy_next_files::ConfigFile;
use std::{
    fs::{self, DirBuilder, OpenOptions, Permissions},
    io,
    os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt, PermissionsExt},
    path::{Component, Path, PathBuf},
};

pub const MODULE: &str = "pam_howdy_next.so";
/// The places where Linux-PAM can look for services, depending on the distribution.
const SERVICES: [&str; 4] = [
    "/etc/pam.conf",
    "/etc/pam.d",
    "/usr/lib/pam.d",
    "/usr/share/pam.d",
];

type Result<T> = std::result::Result<T, String>;

/// Build nothing, and never edit PAM services, enrollments or an existing config.toml.
pub fn install(source: &Path, root: &str, files: &[File]) -> BoxResult<()> {
    if !source.join(COMPLETE).is_file() {
        return Err("run cargo xtask dist as a normal user, then target/dist/xtask install".into());
    }
    for name in files
        .iter()
        .map(|file| file.source.as_str())
        .chain(["config.toml"])
    {
        let path = source.join(name);
        if !inspect(&path)?.is_some_and(|info| info.is_file()) {
            return Err(
                format!("{} is missing; run cargo xtask dist again", path.display()).into(),
            );
        }
    }
    let (config_dir, users) = (path("configdir"), path("usermodelsdir"));
    let trusted = [config_dir, path("modelsdir"), users];
    let destinations = files.iter().map(|file| file.destination.as_str());
    for warning in check(root, &trusted, users, ConfigFile::PATH, destinations)? {
        eprintln!("warning: {warning}");
    }
    let base = base(root);
    directories(base, config_dir, 0o750)?;
    if inspect(&join(base, ConfigFile::PATH))?.is_none() {
        put(base, &source.join("config.toml"), ConfigFile::PATH, 0o640)?;
    }
    directories(base, users, 0o700)?;
    // Writers hold this inode, so never replace it.
    let lock = join(base, users).join(howdy_next_files::WRITER_LOCK);
    if inspect(&lock)?.is_none() {
        create(&lock, 0o600)?;
    }
    for file in files {
        put(
            base,
            &source.join(&file.source),
            &file.destination,
            file.mode,
        )?;
    }
    println!("Installed {}/{MODULE}", path("pamdir"));
    if root.is_empty() {
        println!("For graphical prompts, run systemctl daemon-reload or restart");
    }
    Ok(())
}

/// Keep the configuration and the enrollments, and refuse while a PAM service needs the module.
pub fn uninstall(root: &str, files: &[File]) -> BoxResult<()> {
    let base = staging(root)?;
    let destinations = files.iter().map(|file| file.destination.as_str());
    check_files(base, root.is_empty(), destinations)?;
    if let Some(service) = service(base)? {
        let service = service.display();
        return Err(format!("{service} uses {MODULE}; remove it there first").into());
    }
    for file in files.iter().rev() {
        // An interrupted install can leave the temporary file of `put`, even with the setuid bit.
        for name in [&file.destination, &format!("{}.new", file.destination)] {
            let path = join(base, name);
            absent(fs::remove_file(&path)).map_err(|error| failed("remove", &path, &error))?;
        }
    }
    let private = format!("{}/howdy-next", path("libexecdir"));
    let shared = format!("{}/howdy-next", path("datadir"));
    let polkit = polkit_directory();
    for directory in [
        path("modelsdir"),
        &shared,
        path("licensedir"),
        &private,
        &polkit,
    ] {
        let path = join(base, directory);
        match absent(fs::remove_dir(&path)) {
            Err(error) if error.kind() != io::ErrorKind::DirectoryNotEmpty => {
                return Err(failed("remove", &path, &error).into());
            }
            _ => (),
        }
    }
    let (config, users) = (path("configdir"), path("usermodelsdir"));
    println!("Uninstalled. Kept {config} and {users}");
    Ok(())
}

fn absent(result: io::Result<()>) -> io::Result<()> {
    result.or_else(|error| match error.kind() {
        io::ErrorKind::NotFound => Ok(()),
        _ => Err(error),
    })
}

/// The first PAM service that names the module outside a comment.
fn service(base: &Path) -> Result<Option<PathBuf>> {
    for place in SERVICES.map(|place| join(base, place)) {
        let entries = match fs::read_dir(&place) {
            Ok(entries) => entries
                .map(|entry| entry.map(|entry| entry.path()))
                .collect::<io::Result<Vec<_>>>()
                .map_err(|error| failed("read", &place, &error))?,
            Err(error) if error.kind() == io::ErrorKind::NotFound => continue,
            Err(error) if error.kind() == io::ErrorKind::NotADirectory => vec![place],
            Err(error) => return Err(failed("read", &place, &error)),
        };
        for path in entries {
            let text = match fs::read(&path) {
                Ok(text) => text,
                // A dangling link or a subdirectory is not a service.
                Err(error)
                    if matches!(
                        error.kind(),
                        io::ErrorKind::NotFound | io::ErrorKind::IsADirectory
                    ) =>
                {
                    continue;
                }
                Err(error) => return Err(failed("read", &path, &error)),
            };
            if String::from_utf8_lossy(&text)
                .lines()
                .any(|line| line.split('#').next().unwrap_or_default().contains(MODULE))
            {
                return Ok(Some(path));
            }
        }
    }
    Ok(None)
}

/// Create the missing directories, the last one with `mode`, whatever the umask is.
fn directories(base: &Path, path: &str, mode: u32) -> Result<()> {
    let mut current = base.to_owned();
    let mut parts = path.split('/').filter(|part| !part.is_empty()).peekable();
    while let Some(part) = parts.next() {
        current.push(part);
        let mode = if parts.peek().is_some() { 0o755 } else { mode };
        if inspect(&current)?.is_none() {
            // The staging directory itself may be missing too.
            DirBuilder::new()
                .recursive(true)
                .mode(0o700)
                .create(&current)
                .and_then(|()| fs::set_permissions(&current, Permissions::from_mode(mode)))
                .map_err(|error| failed("create", &current, &error))?;
        }
    }
    Ok(())
}

fn create(path: &Path, mode: u32) -> Result<fs::File> {
    let create = || {
        let file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(0o600)
            .open(path)?;
        file.set_permissions(Permissions::from_mode(mode))?;
        Ok(file)
    };
    create().map_err(|error| failed("create", path, &error))
}

/// Rename into place: a running reader sees the old or the new file, never a partial one.
fn put(base: &Path, source: &Path, destination: &str, mode: u32) -> Result<()> {
    let (parent, _) = destination
        .rsplit_once('/')
        .ok_or("expected absolute files")?;
    directories(base, parent, 0o755)?;
    let path = join(base, destination);
    let temporary = join(base, &format!("{destination}.new"));
    absent(fs::remove_file(&temporary)).map_err(|error| failed("remove", &temporary, &error))?;
    let mut input = fs::File::open(source).map_err(|error| failed("open", source, &error))?;
    // The kernel drops the setuid bit on a write, so set the mode after the contents.
    let mut output = create(&temporary, 0o600)?;
    io::copy(&mut input, &mut output)
        .and_then(|_| output.set_permissions(Permissions::from_mode(mode)))
        .and_then(|()| output.sync_all())
        .and_then(|()| fs::rename(&temporary, &path))
        .map_err(|error| {
            let _ = fs::remove_file(&temporary);
            failed("write", &path, &error)
        })
}

fn base(root: &str) -> &Path {
    Path::new(if root.is_empty() { "/" } else { root })
}

fn staging(root: &str) -> Result<&Path> {
    if !root.is_empty() {
        let parent = |part| part == Component::ParentDir;
        if !root.starts_with('/') || Path::new(root).components().any(parent) {
            return Err(format!("DESTDIR={root} must be absolute and without .."));
        }
        walk(Path::new("/"), root, false)?;
    }
    Ok(base(root))
}

/// Check everything before the first change. Ownership stays a runtime check, because the
/// packager owns a staged tree. Untrusted users must not be able to write to the tree.
fn check<'a>(
    root: &str,
    trusted: &[&str],
    private: &str,
    config: &str,
    files: impl Iterator<Item = &'a str>,
) -> Result<Vec<String>> {
    let base = staging(root)?;
    let mut warnings = Vec::new();
    for directory in trusted {
        for (path, info) in walk(base, directory, false)? {
            if info.permissions().mode() & 0o022 != 0 {
                warn(&mut warnings, &path);
            }
        }
    }
    let path = join(base, private);
    if inspect(&path)?.is_some_and(|info| info.permissions().mode() & 0o7077 != 0) {
        warnings.push(format!(
            "{} must have mode 0700; face login will refuse it",
            path.display()
        ));
    }
    check_files(base, root.is_empty(), files)?;
    // These are kept, so they must already be what the programs accept.
    let lock = format!("{private}/{}", howdy_next_files::WRITER_LOCK);
    for path in [join(base, config), join(base, &lock)] {
        let Some(info) = inspect(&path)? else {
            continue;
        };
        if !info.is_file() || info.nlink() != 1 {
            return Err(format!(
                "{} must be a regular file without symlinks or hard links",
                path.display()
            ));
        }
        if info.permissions().mode() & 0o022 != 0 {
            warn(&mut warnings, &path);
        }
    }
    Ok(warnings)
}

fn check_files<'a>(base: &Path, live: bool, files: impl Iterator<Item = &'a str>) -> Result<()> {
    for file in files {
        let (parent, _) = file.rsplit_once('/').ok_or("expected absolute files")?;
        // A live system can have links such as /lib. A staged tree must not lead outside itself.
        walk(base, parent, live)?;
        // `put` replaces anything else, including the temporary file of an interrupted install.
        for path in [join(base, file), join(base, &format!("{file}.new"))] {
            if inspect(&path)?.is_some_and(|info| info.is_dir()) {
                return Err(format!("{} is a directory", path.display()));
            }
        }
    }
    Ok(())
}

fn warn(warnings: &mut Vec<String>, path: &Path) {
    let text = format!(
        "{} is writable by its group or others; face login will refuse it",
        path.display()
    );
    if !warnings.contains(&text) {
        warnings.push(text);
    }
}

fn join(base: &Path, path: &str) -> PathBuf {
    base.join(path.trim_start_matches('/'))
}

/// Every existing directory below `base` on the way to `path`.
fn walk(base: &Path, path: &str, links: bool) -> Result<Vec<(PathBuf, fs::Metadata)>> {
    let mut found = Vec::new();
    let mut current = base.to_owned();
    for part in path.split('/').filter(|part| !part.is_empty()) {
        current.push(part);
        let Some(mut info) = inspect(&current)? else {
            break;
        };
        if links && info.is_symlink() {
            info = fs::metadata(&current).map_err(|error| failed("inspect", &current, &error))?;
        }
        if !info.is_dir() {
            return Err(format!(
                "{} must be a directory{}",
                current.display(),
                if links { "" } else { ", not a symlink" }
            ));
        }
        found.push((current.clone(), info));
    }
    Ok(found)
}

fn inspect(path: &Path) -> Result<Option<fs::Metadata>> {
    match fs::symlink_metadata(path) {
        Ok(info) => Ok(Some(info)),
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(error) => Err(failed("inspect", path, &error)),
    }
}

fn failed(action: &str, path: &Path, error: &io::Error) -> String {
    format!("cannot {action} {}: {error}", path.display())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::{fs::symlink, net::UnixListener};

    const CONFIG_DIR: &str = "/etc/app";
    const PRIVATE_DIR: &str = "/state";

    fn run(root: &Path, files: &[&str]) -> Result<Vec<String>> {
        let files = files.iter().copied();
        check(
            root.to_str().unwrap(),
            &[CONFIG_DIR],
            PRIVATE_DIR,
            "/etc/app/config.toml",
            files,
        )
    }

    fn fake_dist(dist: &Path) -> Vec<File> {
        let files = crate::files(true);
        fs::create_dir(dist).unwrap();
        for file in &files {
            fs::write(dist.join(&file.source), &file.source).unwrap();
        }
        fs::write(dist.join("config.toml"), "packaged").unwrap();
        fs::write(dist.join(COMPLETE), "").unwrap();
        files
    }

    /// Every path below `root`, without following links.
    fn tree(root: &Path) -> Vec<PathBuf> {
        let mut found = vec![root.to_owned()];
        let mut next = 0;
        while let Some(path) = found.get(next).cloned() {
            next += 1;
            if fs::symlink_metadata(&path).unwrap().is_dir() {
                found.extend(
                    fs::read_dir(path)
                        .unwrap()
                        .map(|entry| entry.unwrap().path()),
                );
            }
        }
        found
    }

    #[test]
    fn an_incomplete_dist_changes_nothing() {
        let temp = tempfile::tempdir().unwrap();
        let temp = temp.path().canonicalize().unwrap();
        let (dist, stage) = (temp.join("dist"), temp.join("stage"));
        let files = fake_dist(&dist);
        for name in files
            .iter()
            .map(|file| file.source.as_str())
            .chain(["config.toml"])
        {
            let (path, aside) = (dist.join(name), temp.join("aside"));
            fs::rename(&path, &aside).unwrap();
            for link in [false, true] {
                if link {
                    symlink(&aside, &path).unwrap();
                }
                let error = install(&dist, stage.to_str().unwrap(), &files).unwrap_err();
                assert!(error.to_string().contains(name), "{error}");
                assert!(!stage.exists());
            }
            fs::rename(&aside, &path).unwrap();
        }
        install(&dist, stage.to_str().unwrap(), &files).unwrap();
    }

    #[test]
    fn links_and_special_files_never_redirect_an_install() {
        let temp = tempfile::tempdir().unwrap();
        let temp = temp.path().canonicalize().unwrap();
        let (dist, stage, outside) = (temp.join("dist"), temp.join("stage"), temp.join("outside"));
        let files = fake_dist(&dist);
        let root = stage.to_str().unwrap();
        let reset = || {
            for path in [&stage, &outside] {
                let _ = fs::remove_dir_all(path);
                fs::create_dir(path).unwrap();
            }
        };
        let rejected = |what: &Path| {
            let before = tree(&stage);
            assert!(install(&dist, root, &files).is_err(), "{}", what.display());
            assert_eq!(tree(&stage), before);
            assert_eq!(tree(&outside).len(), 1);
        };

        reset();
        fs::remove_dir(&stage).unwrap();
        symlink(&outside, &stage).unwrap();
        rejected(&stage);
        fs::remove_file(&stage).unwrap();
        fs::write(&stage, "").unwrap();
        rejected(&stage);
        fs::remove_file(&stage).unwrap();

        // Each directory as a link, a dangling link and a file.
        let parents = files
            .iter()
            .map(|file| file.destination.rsplit_once('/').unwrap().0);
        for directory in parents.chain([path("configdir"), path("usermodelsdir")]) {
            for kind in ["link", "dangling", "file"] {
                reset();
                let path = join(&stage, directory);
                fs::create_dir_all(path.parent().unwrap()).unwrap();
                match kind {
                    "link" => symlink(&outside, &path).unwrap(),
                    "dangling" => symlink(temp.join("missing"), &path).unwrap(),
                    _ => fs::write(&path, "").unwrap(),
                }
                rejected(&path);
            }
        }

        // The kept files must be regular with one link. Every other one is replaced.
        let lock = format!(
            "{}/{}",
            path("usermodelsdir"),
            howdy_next_files::WRITER_LOCK
        );
        let kept = [ConfigFile::PATH, &lock];
        for name in files
            .iter()
            .map(|file| file.destination.as_str())
            .chain(kept)
        {
            for kind in ["link", "hardlink", "socket", "directory", "temporary"] {
                reset();
                let path = join(&stage, name);
                fs::create_dir_all(path.parent().unwrap()).unwrap();
                let victim = temp.join("victim");
                fs::write(&victim, "victim").unwrap();
                fs::set_permissions(&victim, Permissions::from_mode(0o600)).unwrap();
                match kind {
                    "link" => symlink(&victim, &path).unwrap(),
                    "hardlink" => fs::hard_link(&victim, &path).unwrap(),
                    // Bind through a short name: a socket address holds 107 bytes.
                    "socket" => {
                        drop(UnixListener::bind(temp.join("s")).unwrap());
                        fs::rename(temp.join("s"), &path).unwrap();
                    }
                    "directory" => fs::create_dir(&path).unwrap(),
                    _ => fs::create_dir(join(&stage, &format!("{name}.new"))).unwrap(),
                }
                if name == lock && kind == "temporary" {
                    install(&dist, root, &files).unwrap();
                } else if kept.contains(&name) || matches!(kind, "directory" | "temporary") {
                    rejected(&path);
                } else {
                    install(&dist, root, &files).unwrap();
                    assert!(fs::symlink_metadata(&path).unwrap().is_file());
                }
                assert_eq!(fs::read_to_string(&victim).unwrap(), "victim");
                assert_eq!(fs::metadata(&victim).unwrap().mode() & 0o7777, 0o600);
            }
        }
    }

    #[test]
    fn install_upgrade_and_uninstall_keep_user_data() {
        let temp = tempfile::tempdir().unwrap();
        let temp = temp.path().canonicalize().unwrap();
        // DESTDIR can have a trailing slash and any UTF-8 name.
        let (dist, stage) = (temp.join("dist"), temp.join("stage ทดสอบ"));
        let root = &format!("{}/", stage.display());
        let files = fake_dist(&dist);
        fs::remove_file(dist.join(COMPLETE)).unwrap();
        assert!(install(&dist, root, &files).is_err());
        assert!(!stage.exists());
        fs::write(dist.join(COMPLETE), "").unwrap();
        install(&dist, root, &files).unwrap();

        let mode = |path: &str| fs::metadata(join(&stage, path)).unwrap().mode() & 0o7777;
        for file in &files {
            assert_eq!(mode(&file.destination), file.mode, "{}", file.destination);
        }
        let users = path("usermodelsdir");
        assert_eq!(
            (mode(path("configdir")), mode(ConfigFile::PATH)),
            (0o750, 0o640)
        );
        assert_eq!((mode(users), mode(path("bindir"))), (0o700, 0o755));

        // An upgrade replaces a link itself, clears a stale temporary file and keeps user data.
        let config = join(&stage, ConfigFile::PATH);
        fs::write(&config, "edited").unwrap();
        let enrollment = join(&stage, users).join("kept.bin");
        fs::write(&enrollment, "face").unwrap();
        let lock = join(&stage, users).join(howdy_next_files::WRITER_LOCK);
        let inode = fs::metadata(&lock).unwrap().ino();
        assert_eq!(fs::metadata(&lock).unwrap().mode() & 0o7777, 0o600);
        let module = join(&stage, &files.last().unwrap().destination);
        let outside = temp.join("outside");
        fs::write(&outside, "outside").unwrap();
        fs::remove_file(&module).unwrap();
        symlink(&outside, &module).unwrap();
        symlink(&outside, module.with_extension("so.new")).unwrap();
        install(&dist, root, &files).unwrap();
        assert!(fs::symlink_metadata(&module).unwrap().is_file());
        assert!(!module.with_extension("so.new").exists());
        assert_eq!(fs::metadata(&lock).unwrap().ino(), inode);

        // A service that names a missing module can lock everyone out.
        for service in [
            "etc/pam.conf",
            "etc/pam.d/login",
            "usr/lib/pam.d/login",
            "usr/share/pam.d/login",
        ] {
            let path = stage.join(service);
            fs::create_dir_all(path.parent().unwrap()).unwrap();
            fs::write(&path, format!("auth required {MODULE}\n")).unwrap();
            let error = uninstall(root, &files).unwrap_err().to_string();
            assert!(error.contains(service), "{error}");
            assert!(module.exists());
            fs::write(&path, format!("# auth required {MODULE}\n")).unwrap();
        }
        let unrelated = join(&stage, path("licensedir")).join("unrelated");
        fs::write(&unrelated, "").unwrap();
        symlink(&outside, module.with_extension("so.new")).unwrap();
        for _ in 0..2 {
            uninstall(root, &files).unwrap();
        }
        assert!(
            files
                .iter()
                .all(|file| !join(&stage, &file.destination).exists())
        );
        assert!(fs::symlink_metadata(module.with_extension("so.new")).is_err());
        assert!(!join(&stage, path("modelsdir")).exists() && unrelated.exists());
        for (path, text) in [
            (&config, "edited"),
            (&enrollment, "face"),
            (&outside, "outside"),
        ] {
            assert_eq!(fs::read_to_string(path).unwrap(), text);
        }
    }

    #[test]
    fn unsafe_destinations_are_refused_and_nothing_is_created() {
        let temp = tempfile::tempdir().unwrap();
        // The temporary directory itself may be behind a symlink.
        let base = temp.path().canonicalize().unwrap();
        let stage = base.join("stage");
        assert_eq!(run(&stage, &["/usr/bin/app"]), Ok(vec![]));
        assert!(!stage.exists());

        fs::create_dir_all(stage.join("usr/bin/app")).unwrap();
        assert!(
            run(&stage, &["/usr/bin/app"])
                .unwrap_err()
                .contains("is a directory")
        );
        fs::write(stage.join("usr/file"), "").unwrap();
        assert!(run(&stage, &["/usr/file/app"]).is_err());
        symlink("bin", stage.join("usr/sbin")).unwrap();
        assert!(
            run(&stage, &["/usr/sbin/other"])
                .unwrap_err()
                .contains("symlink")
        );
        // Only a live install may pass through links; `walk` decides that alone.
        assert_eq!(walk(&stage, "/usr/sbin", true).unwrap().len(), 2);

        symlink(&stage, base.join("link")).unwrap();
        assert!(run(&base.join("link"), &[]).is_err());
        assert!(run(Path::new("stage"), &[]).is_err());
        assert!(run(&base.join("stage/../stage"), &[]).is_err());
    }

    #[test]
    fn an_existing_enrollment_directory_must_be_private() {
        let temp = tempfile::tempdir().unwrap();
        let stage = temp.path().canonicalize().unwrap();
        let private = join(&stage, PRIVATE_DIR);
        fs::create_dir(&private).unwrap();
        for (mode, count) in [(0o700, 0), (0o750, 1), (0o755, 1), (0o2700, 1)] {
            fs::set_permissions(&private, Permissions::from_mode(mode)).unwrap();
            assert_eq!(run(&stage, &[]).unwrap().len(), count, "{mode:o}");
        }
    }

    #[test]
    fn an_existing_configuration_must_be_usable_at_runtime() {
        let temp = tempfile::tempdir().unwrap();
        let stage = temp.path().canonicalize().unwrap();
        let dir = stage.join("etc/app");
        let config = dir.join("config.toml");
        fs::create_dir_all(&dir).unwrap();
        for path in [&stage.join("etc"), &dir] {
            fs::set_permissions(path, Permissions::from_mode(0o755)).unwrap();
        }
        fs::write(&config, "").unwrap();
        fs::set_permissions(&config, Permissions::from_mode(0o640)).unwrap();
        assert_eq!(run(&stage, &[]), Ok(vec![]));
        for path in [&config, &dir] {
            let mode = fs::metadata(path).unwrap().permissions();
            fs::set_permissions(path, Permissions::from_mode(0o775)).unwrap();
            let warnings = run(&stage, &[]).unwrap();
            assert!(matches!(&warnings[..], [text] if text.contains(path.to_str().unwrap())));
            fs::set_permissions(path, mode).unwrap();
        }
        fs::hard_link(&config, dir.join("alias")).unwrap();
        assert!(run(&stage, &[]).is_err());
        fs::remove_file(&config).unwrap();
        symlink("alias", &config).unwrap();
        assert!(run(&stage, &[]).is_err());
        fs::remove_file(&config).unwrap();
        fs::rename(&dir, stage.join("etc/real")).unwrap();
        symlink("real", &dir).unwrap();
        assert!(run(&stage, &[]).unwrap_err().contains("symlink"));
    }
}
