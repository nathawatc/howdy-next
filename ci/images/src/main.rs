mod layers;

use serde_json::Value;
use std::env;
use std::error::Error;
use std::fs::{self, File};
use std::io::{self, Write};
use std::os::unix::fs::MetadataExt;
use std::path::Path;
use std::process::{Command, Stdio};

type Result<T> = std::result::Result<T, Box<dyn Error>>;
const USAGE: &str = "usage: ci-images <build|verify|push> <arch|nix>";
const NIX_TAG: &str = "2.36.1-3";
// Pin reviewed platform manifests, not moving upstream tags or their indexes.
const AMD64: &str = "docker.io/library/archlinux@sha256:4d20337386fe97f8da4f9815250ea19adbb813db31a8e2cf47d9c8dceefd6c7b";
const ARM64: &str = "docker.io/lfdevs/archlinuxarm@sha256:d77d9bc2aa972d592aede00c9e2343c21cd0b2714782749716b71907a1a5681a";

fn podman(args: &[&str]) -> Command {
    let mut cmd = Command::new("podman");
    cmd.arg("--remote=false").args(args);
    cmd
}

fn run(cmd: &mut Command) -> Result<()> {
    let status = cmd.status()?;
    if !status.success() {
        return Err(format!("{cmd:?} failed: {status}").into());
    }
    Ok(())
}

fn output(cmd: &mut Command) -> Result<String> {
    let result = cmd.stderr(Stdio::inherit()).output()?;
    if !result.status.success() {
        return Err(format!("{cmd:?} failed: {}", result.status).into());
    }
    Ok(String::from_utf8(result.stdout)?.trim().to_owned())
}

fn build(source: &Path, revision: &str, arch: &str, base: Option<&str>) -> Result<String> {
    let file = source.with_extension("iid");
    let mut cmd = podman(&[
        "build",
        "--pull=always",
        "--no-cache",
        "--format=oci",
        "--platform",
        &format!("linux/{arch}"),
        "--label",
        &format!("org.opencontainers.image.revision={revision}"),
        "--iidfile",
    ]);
    cmd.arg(&file).current_dir(source);
    if let Some(base) = base {
        let machine = if arch == "amd64" { "x86_64" } else { "aarch64" };
        cmd.args([
            "--build-arg",
            &format!("BASE_IMAGE={base}"),
            "--build-arg",
            &format!("NATIVE_MACHINE={machine}"),
            "-f",
            "ci/archlinux/Containerfile",
        ]);
    } else {
        cmd.args(["-f", "ci/nix/Containerfile"]);
    }
    run(cmd.arg("."))?;
    let raw = fs::read_to_string(&file)?;
    fs::remove_file(file)?;
    Ok(raw
        .trim()
        .strip_prefix("sha256:")
        .filter(|id| layers::hex_id(id))
        .ok_or("invalid build ID")?
        .to_owned())
}

fn inspect(id: &str, arch: &str, revision: &str, base: Option<&str>) -> Result<Value> {
    let images: Value = serde_json::from_str(&output(&mut podman(&["image", "inspect", id]))?)?;
    let image = &images[0];
    check_identity(image, id, arch, revision, base)?;
    Ok(image.clone())
}

fn check_identity(
    image: &Value,
    id: &str,
    arch: &str,
    revision: &str,
    base: Option<&str>,
) -> Result<()> {
    if image["Os"] != "linux"
        || image["Architecture"] != arch
        || image["Id"] != id
        || image["Labels"]["org.opencontainers.image.revision"] != revision
        || base.is_some_and(|b| image["Labels"]["org.opencontainers.image.base.name"] != b)
    {
        return Err(format!("wrong platform, base or revision for {arch}").into());
    }
    Ok(())
}

fn verify(source: &Path, id: &str, arch: &str, image: &Value, nix: bool) -> Result<()> {
    let mut cmd = podman(&[
        "run",
        "--rm",
        "--pull=never",
        "--network=none",
        "--platform",
        &format!("linux/{arch}"),
        "-v",
        &format!("{}:/workspace:ro", source.display()),
        "-w",
        "/workspace",
    ]);
    if nix {
        return run(cmd.args(["-e", "HOME=/root", id, "bash", "ci/nix/verify.sh"]));
    }
    let dir = tempfile::tempdir()?;
    run(
        podman(&["save", "--format=docker-dir", "--compress=false", "-o"])
            .arg(dir.path())
            .arg(id),
    )?;
    layers::check(
        dir.path(),
        id,
        image["RootFS"]["Layers"]
            .as_array()
            .ok_or("missing diff IDs")?,
    )?;
    fs::create_dir_all(source.join("build"))?;
    run(cmd.args([
        "--user",
        "nobody",
        "-e",
        "HOME=/tmp",
        "-e",
        "HOWDY_FACE_MODEL_FIXTURE_DIR=/opt/howdy-test-models",
        "--tmpfs",
        "/workspace/build:rw,exec,mode=1777",
        id,
        "bash",
        "ci/test.sh",
        "image",
    ]))
}

fn check_index(index: &Value, images: &[Value]) -> Result<()> {
    let entries = index["manifests"].as_array().ok_or("missing manifests")?;
    if index["schemaVersion"] != 2
        || index["mediaType"] != "application/vnd.oci.image.index.v1+json"
        || entries.len() != 2
        || images.len() != 2
    {
        return Err("expected one two-platform OCI index".into());
    }
    for ((entry, image), arch) in entries.iter().zip(images).zip(["amd64", "arm64"]) {
        if entry["platform"]["os"] != "linux"
            || entry["platform"]["architecture"] != arch
            || entry["mediaType"] != "application/vnd.oci.image.manifest.v1+json"
            || entry["digest"] != image["Digest"]
            || !entry["digest"]
                .as_str()
                .and_then(|d| d.strip_prefix("sha256:"))
                .is_some_and(layers::hex_id)
        {
            return Err(format!("wrong local manifest for {arch}").into());
        }
    }
    Ok(())
}

fn publish(state: &Path, cmd: &mut Command, destination: &str) -> Result<()> {
    // A killed parent can leave Podman running. Claim the verified set before it starts.
    let pending = state.with_extension("publishing");
    fs::rename(state, &pending)?;
    run(cmd.arg(destination)).map_err(|err| {
        format!("publication of {destination} unconfirmed: {err}; inspect the registry before retrying ({})", pending.display())
    })?;
    // Neither a broken diagnostic stream nor local cleanup can undo publication.
    let _ = writeln!(io::stderr(), "Published {destination}");
    if let Err(err) = fs::remove_file(&pending) {
        let _ = writeln!(
            io::stderr(),
            "warning: could not remove {}: {err}; do not republish",
            pending.display()
        );
    }
    Ok(())
}

fn push_arch(state: &Path, ids: &[String], images: &[Value], destination: &str) -> Result<()> {
    let name = format!("localhost/howdy-ci-{}", std::process::id());
    let list = output(
        podman(&["manifest", "create", &name])
            .args(ids.iter().map(|id| format!("containers-storage:{id}"))),
    )?;
    let result = (|| {
        let index = output(&mut podman(&["manifest", "inspect", &list]))?;
        check_index(&serde_json::from_str(&index)?, images)?;
        publish(
            state,
            &mut podman(&[
                "manifest",
                "push",
                "--all",
                "--format=oci",
                "--compression-format=zstd",
                "--compression-level=20",
                "--retry=0",
                &list,
            ]),
            destination,
        )
    })();
    if let Err(err) = run(&mut podman(&["manifest", "rm", &list])) {
        let _ = writeln!(
            io::stderr(),
            "warning: local manifest cleanup failed: {err}"
        );
    }
    result
}

fn destination(source: &Path, target: &str) -> Result<String> {
    if target == "arch" {
        return Ok("docker://ghcr.io/nathawatc/howdy-next/ci-archlinux:latest".into());
    }
    let base = fs::read_to_string(source.join("ci/nix/Containerfile"))?;
    let version = base
        .lines()
        .next()
        .and_then(|s| s.strip_prefix("FROM docker.io/nixos/nix:"))
        .ok_or("missing Nix version")?;
    NIX_TAG
        .strip_prefix(&format!("{version}-"))
        .ok_or("Nix image tag must match the base version")?
        .parse::<u32>()?;
    Ok(format!(
        "docker://ghcr.io/nathawatc/howdy-next/ci-nix:{NIX_TAG}"
    ))
}

fn write_state(state: &Path, ids: &[String], verified: bool) -> Result<()> {
    let file = tempfile::NamedTempFile::new_in(state.parent().ok_or("missing runtime directory")?)?;
    serde_json::to_writer(&file, &(ids, verified))?;
    file.persist(state)?;
    Ok(())
}

fn local_ids(state: &Path, count: usize, action: &str) -> Result<Vec<String>> {
    let (ids, verified): (Vec<String>, bool) = serde_json::from_slice(&fs::read(state)?)
        .map_err(|_| "incomplete image build; run build again")?;
    if ids.len() != count
        || ids.iter().any(|id| !layers::hex_id(id))
        || ids.windows(2).any(|pair| pair[0] == pair[1])
    {
        return Err("invalid local image set".into());
    }
    match action {
        "verify" => write_state(state, &ids, false)?,
        "push" if verified => (),
        _ => return Err("verify the local build before pushing".into()),
    }
    Ok(ids)
}

fn lock_state(runtime: &Path, state: &Path) -> Result<File> {
    let dir = runtime.symlink_metadata()?;
    if !runtime.is_absolute()
        || !dir.is_dir()
        || dir.mode() & 0o077 != 0
        || dir.uid() != fs::metadata("/proc/self")?.uid()
    {
        return Err("expected a private, user-owned XDG_RUNTIME_DIR".into());
    }
    let path = runtime.join("howdy-ci-images.lock");
    for file in [path.as_path(), state] {
        match file.symlink_metadata() {
            Ok(m) if m.is_file() && m.nlink() == 1 && m.uid() == dir.uid() => (),
            Ok(_) => return Err(format!("unsafe image state: {}", file.display()).into()),
            Err(e) if e.kind() == io::ErrorKind::NotFound => (),
            Err(e) => return Err(e.into()),
        }
    }
    let lock = File::options().create(true).append(true).open(path)?;
    lock.try_lock()?;
    let pending = state.with_extension("publishing");
    if pending.try_exists()? {
        return Err(format!(
            "unresolved publication: {}; check for a running push and inspect the registry before clearing it",
            pending.display()
        ).into());
    }
    Ok(lock)
}

fn main() -> Result<()> {
    let args: Vec<_> = env::args().skip(1).collect();
    let [action, target] = args.as_slice() else {
        return Err(USAGE.into());
    };
    let platforms: &[(&str, Option<&str>)] = match target.as_str() {
        "arch" => &[("amd64", Some(AMD64)), ("arm64", Some(ARM64))],
        "nix" => &[("amd64", None)],
        _ => return Err(USAGE.into()),
    };
    if !matches!(action.as_str(), "build" | "verify" | "push") {
        return Err(USAGE.into());
    }
    let runtime = env::var("XDG_RUNTIME_DIR")?;
    let runtime = Path::new(&runtime);
    let state = runtime.join(format!("howdy-ci-{target}.json"));
    let _lock = lock_state(runtime, &state)?;
    if !output(Command::new("git").args([
        "--no-pager",
        "--no-optional-locks",
        "status",
        "--porcelain",
    ]))?
    .is_empty()
    {
        return Err("use a clean, trusted checkout".into());
    }
    let revision = output(Command::new("git").args(["--no-pager", "rev-parse", "HEAD"]))?;
    let tmp = tempfile::tempdir()?;
    let source = tmp.path().join("source");
    let archive = tmp.path().join("source.tar");
    run(Command::new("git")
        .args(["--no-pager", "archive", &revision, "-o"])
        .arg(&archive))?;
    tar::Archive::new(File::open(archive)?).unpack(&source)?;
    for (path, compiled) in [
        ("main.rs", include_str!("main.rs")),
        ("layers.rs", include_str!("layers.rs")),
    ] {
        if fs::read_to_string(source.join("ci/images/src").join(path))? != compiled {
            return Err("rebuild ci-images from this checkout".into());
        }
    }
    let destination = destination(&source, target)?;
    // Invalidate the whole pair before starting. Never recover a missing half by tag.
    if action == "build" {
        write_state(&state, &[], false)?;
        let ids = platforms
            .iter()
            .map(|&(arch, base)| build(&source, &revision, arch, base))
            .collect::<Result<Vec<_>>>()?;
        return write_state(&state, &ids, false);
    }
    let ids = local_ids(&state, platforms.len(), action)
        .map_err(|e| format!("{target} local build: {e}"))?;
    let mut images = Vec::new();
    for (id, &(arch, base)) in ids.iter().zip(platforms) {
        let image = inspect(id, arch, &revision, base)?;
        if action == "verify" {
            verify(&source, id, arch, &image, base.is_none())?;
        }
        images.push(image);
    }
    if action == "verify" {
        return write_state(&state, &ids, true);
    }
    if target == "arch" {
        push_arch(&state, &ids, &images, &destination)
    } else {
        publish(
            &state,
            &mut podman(&[
                "push",
                "--compression-format=zstd",
                "--compression-level=20",
                "--retry=0",
                &ids[0],
            ]),
            &destination,
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn publication_needs_no_workflow_or_profile_files() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        assert_eq!(
            destination(root, "arch").unwrap(),
            "docker://ghcr.io/nathawatc/howdy-next/ci-archlinux:latest"
        );
        fs::create_dir_all(root.join("ci/nix")).unwrap();
        let base = root.join("ci/nix/Containerfile");
        fs::write(&base, include_str!("../../nix/Containerfile")).unwrap();
        assert_eq!(
            destination(root, "nix").unwrap(),
            format!("docker://ghcr.io/nathawatc/howdy-next/ci-nix:{NIX_TAG}")
        );
        fs::write(base, "FROM docker.io/nixos/nix:0").unwrap();
        assert!(destination(root, "nix").is_err());
    }

    #[test]
    fn only_complete_verified_builds_can_be_pushed() {
        let dir = tempfile::tempdir().unwrap();
        let state = dir.path().join("arch");
        let a = "a".repeat(64);
        let b = "b".repeat(64);
        let push = || local_ids(&state, 2, "push");
        assert!(push().is_err());
        for partial in ["", "[[\"unfinished\""] {
            fs::write(&state, partial).unwrap();
            assert!(push().is_err());
        }
        for bad in [
            json!(null),
            json!([[a], true]),
            json!([[a, a], true]),
            json!([[a, "latest"], true]),
            json!([[a, b], false]),
        ] {
            fs::write(&state, bad.to_string()).unwrap();
            assert!(push().is_err());
        }
        fs::write(&state, json!([[a, b], true]).to_string()).unwrap();
        assert_eq!(push().unwrap(), [a, b]);
        local_ids(&state, 2, "verify").unwrap();
        assert!(push().is_err());
    }

    #[test]
    fn stale_or_substituted_images_are_rejected() {
        let id = "a".repeat(64);
        let image = json!({"Os":"linux", "Architecture":"arm64", "Id":id, "Labels":{
            "org.opencontainers.image.revision":"current", "org.opencontainers.image.base.name":ARM64
        }});
        let check = |image: &Value| check_identity(image, &id, "arm64", "current", Some(ARM64));
        check(&image).unwrap();
        for field in [
            "/Id",
            "/Os",
            "/Architecture",
            "/Labels/org.opencontainers.image.revision",
            "/Labels/org.opencontainers.image.base.name",
        ] {
            let mut stale = image.clone();
            *stale.pointer_mut(field).unwrap() = json!("stale");
            assert!(check(&stale).is_err(), "{field}");
        }
    }

    fn runtime_dir() -> tempfile::TempDir {
        use std::os::unix::fs::PermissionsExt;
        tempfile::Builder::new()
            .permissions(fs::Permissions::from_mode(0o700))
            .tempdir()
            .unwrap()
    }

    #[test]
    fn concurrent_commands_and_linked_state_are_rejected() {
        let dir = runtime_dir();
        let state = dir.path().join("arch.json");
        let lock = lock_state(dir.path(), &state).unwrap();
        assert!(lock_state(dir.path(), &dir.path().join("nix.json")).is_err());
        drop(lock);
        let victim = dir.path().join("other");
        fs::write(&victim, "keep").unwrap();
        let lock_path = dir.path().join("howdy-ci-images.lock");
        fs::remove_file(&lock_path).unwrap();
        for path in [&state, &lock_path] {
            std::os::unix::fs::symlink(&victim, path).unwrap();
            assert!(lock_state(dir.path(), &state).is_err());
            fs::remove_file(path).unwrap();
        }
        std::os::unix::fs::symlink(&victim, &state).unwrap();
        write_state(&state, &[], false).unwrap();
        assert!(!state.is_symlink());
        assert_eq!(fs::read_to_string(victim).unwrap(), "keep");
    }

    #[test]
    fn publication_consumes_state_even_when_cleanup_fails_or_push_is_interrupted() {
        for (script, success, blocked) in [
            (
                "test -f arch.publishing && test ! -e arch.json",
                true,
                false,
            ),
            ("rm arch.publishing && mkdir arch.publishing", true, true),
            ("exit 1", false, true),
            ("kill -TERM $$", false, true),
        ] {
            let dir = runtime_dir();
            let state = dir.path().join("arch.json");
            fs::write(&state, b"verified").unwrap();
            let mut cmd = Command::new("sh");
            cmd.current_dir(dir.path()).args(["-c", script]);
            assert_eq!(
                publish(&state, &mut cmd, "test").is_ok(),
                success,
                "{script}"
            );
            assert!(!state.exists());
            assert_eq!(lock_state(dir.path(), &state).is_err(), blocked, "{script}");
            assert!(publish(&state, &mut cmd, "test").is_err());
        }
    }

    #[test]
    fn index_must_match_both_local_manifests() {
        let images = ["a", "b"].map(|c| json!({"Digest":format!("sha256:{}",c.repeat(64))}));
        let entries = ["amd64", "arm64"]
            .into_iter()
            .zip(&images)
            .map(|(arch, image)| {
                json!({
                    "mediaType":"application/vnd.oci.image.manifest.v1+json",
                    "platform":{"os":"linux","architecture":arch},"digest":image["Digest"]
                })
            })
            .collect::<Vec<_>>();
        let index = json!({"schemaVersion":2,"mediaType":"application/vnd.oci.image.index.v1+json","manifests":entries});
        check_index(&index, &images).unwrap();
        for bad in [
            json!(null),
            json!([entries[0]]),
            json!([entries[0], entries[0]]),
            json!([entries[0], entries[1], entries[0]]),
        ] {
            let mut changed = index.clone();
            changed["manifests"] = bad;
            assert!(check_index(&changed, &images).is_err());
        }
        for key in ["digest", "mediaType", "platform"] {
            let mut changed = index.clone();
            changed["manifests"][1][key] = Value::Null;
            assert!(check_index(&changed, &images).is_err());
        }
    }
}
