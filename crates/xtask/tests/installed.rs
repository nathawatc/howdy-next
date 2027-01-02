//! Run the installed programs against a throwaway root in private user, mount and PID namespaces.
//!
//! The test starts itself again below `unshare`, where it is root only over that directory. The
//! host's files, camera, uinput and PAM configuration stay untouched. It needs subordinate UID
//! ranges and util-linux 2.41 or newer.
//!
//! No path of a distribution matters. Howdy Next gets a prefix of its own, and the tools come from
//! PATH.
//!
//! Most checks start an ignored test of another crate under the account, configuration, system call
//! filter or terminal that it needs.

use howdy_next_files::UserName;
use rustix::{
    fs::{Mode, symlink},
    mount::{MountFlags, mount, mount_bind, mount_bind_recursive},
    process::umask,
};
use std::{
    collections::{BTreeMap, BTreeSet},
    env,
    ffi::CStr,
    fs::{self, Permissions},
    io::{BufRead, BufReader, Write},
    os::unix::fs::{MetadataExt, PermissionsExt, chown},
    path::{Path, PathBuf},
    process::{Command, Output, Stdio},
};

const STAGE: &str = "HOWDY_NEXT_TEST_STAGE";
const HOST: &str = env!("XTASK_TARGET");
const LIBEXEC: &str = "howdy/libexec/howdy-next";
const USERS: &str = "var/lib/howdy-next/user-models";
const CONFIG: &str = "etc/howdy-next/config.toml";
const GOOD_CONFIG: &str = "core.abort_if_lid_closed = false\n";
const PROGRAMS: [&str; 4] = [
    "howdy-next",
    "howdy-next-compare",
    "howdy-next-auth-helper",
    "libpam_howdy_next.so",
];
const MODELS: [&str; 2] = ["face_detection_yunet_2026may.onnx", "MobileFaceNet.onnx"];

/// Accounts of the throwaway root, from UID 1000, named after the state of their enrollment.
const ACCOUNTS: [&str; 5] = ["ready", "missing", "empty", "public", "foreign"];
/// Programs that the checks run from `/tools`.
const TOOLS: [&str; 8] = [
    "cat", "cmp", "env", "grep", "script", "setpriv", "sleep", "timeout",
];
const AS_ROOT: &str = "/tools/setpriv --reuid 0 --regid 0 --clear-groups";
const AS_READY: &str = "/tools/setpriv --reuid 1000 --regid 1000 --clear-groups";
const FILTERED: &str = "/tools/setpriv --no-new-privs --seccomp-filter /deny.bpf";

/// Exits with the code after it, but only if PAM passed the right argument and descriptors.
const COMPARE_FIXTURE: &str = r#"#!/bin/sh
fd=/proc/self/fd
test "$*" = --compare && test -S $fd/2 && test -S $fd/3 && ! test $fd/2 -ef $fd/3 &&
	/tools/cmp -s $fd/4 /etc/howdy-next/config.toml &&
	test "$(/tools/cat $fd/5)" = fixture && exit "#;
/// `pam_exec` passes the token on standard input without a newline.
const VERIFY_FIXTURE: &str =
    "#!/bin/sh\nexec 3<&0\nprintf fixture-secret | /tools/cmp -s - /proc/self/fd/3\n";

/// Every installed file with its mode, and the directories that are not 0755.
const INSTALLED: [(&str, u32); 24] = [
    ("etc/howdy-next", 0o750),
    ("etc/howdy-next/config.toml", 0o640),
    ("var/lib/howdy-next/user-models", 0o700),
    ("var/lib/howdy-next/user-models/.writers.lock", 0o600),
    ("howdy/bin/howdy-next", 0o755),
    ("howdy/libexec/howdy-next/howdy-next-auth-helper", 0o4755),
    ("howdy/libexec/howdy-next/howdy-next-compare", 0o755),
    ("howdy/lib/security/pam_howdy_next.so", 0o755),
    (
        "howdy/share/howdy-next/models/face_detection_yunet_2026may.onnx",
        0o644,
    ),
    ("howdy/share/howdy-next/models/MobileFaceNet.onnx", 0o644),
    ("howdy/share/locale/ru/LC_MESSAGES/howdy-next.mo", 0o644),
    ("howdy/share/locale/th/LC_MESSAGES/howdy-next.mo", 0o644),
    ("howdy/share/locale/vi/LC_MESSAGES/howdy-next.mo", 0o644),
    ("howdy/share/man/man1/howdy-next.1", 0o644),
    ("howdy/share/man/man5/howdy-next.toml.5", 0o644),
    ("howdy/share/man/man8/pam_howdy_next.8", 0o644),
    ("howdy/share/licenses/howdy-next/LICENSE", 0o644),
    (
        "howdy/share/licenses/howdy-next/MOBILEFACENET-APACHE-2.0.txt",
        0o644,
    ),
    (
        "howdy/share/licenses/howdy-next/THIRD_PARTY_NOTICES.md",
        0o644,
    ),
    ("howdy/share/licenses/howdy-next/YUNET-MIT.txt", 0o644),
    ("howdy/share/bash-completion/completions/howdy-next", 0o644),
    ("howdy/share/zsh/site-functions/_howdy-next", 0o644),
    (
        "howdy/share/fish/vendor_completions.d/howdy-next.fish",
        0o644,
    ),
    (
        "howdy/lib/systemd/system/polkit-agent-helper@.service.d/10-howdy-next.conf",
        0o644,
    ),
];

#[test]
#[ignore = "builds a release and needs subordinate UID ranges and util-linux 2.41"]
fn installed_programs() {
    if let Some(stage) = env::var_os(STAGE) {
        return inside(Path::new(&stage));
    }
    let stage = tempfile::tempdir().unwrap();
    build(stage.path());
    let status = Command::new("unshare")
        .args(["--user", "--map-root-user", "--map-auto", "--mount"])
        .args(["--pid", "--fork", "--kill-child"])
        .arg(env::current_exe().unwrap())
        .args(["--ignored", "--exact", "installed_programs", "--nocapture"])
        .env(STAGE, stage.path())
        .status()
        .unwrap();
    assert!(status.success(), "see the FAIL lines above");
}

/// Collect the release in `stage/dist`, and debug programs and test binaries in `stage`.
fn build(stage: &Path) {
    let workspace = Path::new(env!("CARGO_MANIFEST_DIR"))
        .ancestors()
        .nth(2)
        .unwrap();
    // Copy only what this run builds, whatever the caller configured.
    let target = workspace.join("target");
    let mut dist = Command::new(env!("CARGO_BIN_EXE_xtask"));
    dist.current_dir(workspace)
        .args(["dist", "prefix=/howdy"])
        .env("CARGO_TARGET_DIR", &target);
    if let Some(models) = env::var_os("HOWDY_NEXT_MODEL_DIR") {
        dist.arg("--models").arg(models);
    }
    assert!(dist.status().unwrap().success(), "xtask dist failed");
    fs::create_dir(stage.join("dist")).unwrap();
    fs::create_dir(stage.join("root")).unwrap();
    for entry in fs::read_dir(target.join("dist")).unwrap() {
        let entry = entry.unwrap();
        fs::copy(entry.path(), stage.join("dist").join(entry.file_name())).unwrap();
    }

    let cargo = |arguments: &str| {
        let output = Command::new(env::var_os("CARGO").unwrap_or_else(|| "cargo".into()))
            .current_dir(workspace)
            .args(arguments.split_whitespace())
            .args(["--offline", "--locked", "--message-format=json"])
            .env("CARGO_TARGET_DIR", &target)
            .env("CARGO_BUILD_TARGET", HOST)
            .env("HOWDY_NEXT_INSTALL_prefix", "/howdy")
            .stderr(Stdio::inherit())
            .output()
            .unwrap();
        assert!(output.status.success(), "cargo {arguments} failed");
        String::from_utf8(output.stdout).unwrap()
    };
    cargo("build --workspace --bins --lib");
    cargo("build -p howdy-next-compare --example installed_lockdown");
    let debug = target.join(HOST).join("debug");
    for program in PROGRAMS {
        fs::copy(debug.join(program), stage.join(program)).unwrap();
    }
    let lockdown = debug.join("examples/installed_lockdown");
    fs::copy(lockdown, stage.join("installed_lockdown")).unwrap();
    for (name, selection) in [
        ("runtime", "-p howdy-next-runtime --lib"),
        ("helper", "-p howdy-next-auth-helper --test cli"),
        ("compare", "-p howdy-next-compare --test entry"),
        ("cli", "-p howdy-next --bin howdy-next"),
        ("pam", "-p howdy-next-pam --lib"),
        ("storage", "-p howdy-next-storage --lib"),
    ] {
        let messages = cargo(&format!("test --no-run {selection}"));
        // Cargo also reports the programs that a test needs. Its test profile marks the test.
        let binaries: Vec<_> = messages
            .lines()
            .filter(|line| line.contains(r#""test":true},"features""#))
            .filter_map(|line| line.split_once(r#""executable":""#)?.1.split('"').next())
            .collect();
        let [binary] = binaries[..] else {
            panic!("expected one test binary for {selection}: {binaries:?}")
        };
        fs::copy(binary, stage.join(name)).unwrap();
    }
}

fn inside(stage: &Path) {
    umask(Mode::from_raw_mode(0o022));
    mount_root();
    populate(stage);
    let mut checks = Checks { failed: Vec::new() };
    helper(&mut checks);
    worker(&mut checks, stage);
    sessions(&mut checks, stage);
    denied_system_calls(&mut checks);
    damaged_enrollments(&mut checks);
    authentication(&mut checks, stage);
    checks.report("install", installer(stage));
    checks.report("pam-exports", exports(stage));
    assert!(checks.failed.is_empty(), "failed: {:?}", checks.failed);
}

/// The throwaway root, in the stage directory because not every system has /mnt.
fn root() -> PathBuf {
    Path::new(&env::var_os(STAGE).unwrap()).join("root")
}

fn at(path: &str) -> PathBuf {
    root().join(path)
}

/// Write a file with an exact mode, whatever it had before.
fn put(path: &str, bytes: impl AsRef<[u8]>, mode: u32) {
    fs::write(at(path), bytes).unwrap();
    set_mode(path, mode);
}

fn set_mode(path: &str, mode: u32) {
    fs::set_permissions(at(path), Permissions::from_mode(mode)).unwrap();
}

fn configure(text: &str) {
    put(CONFIG, text, 0o644);
}

fn mount_root() {
    let none = MountFlags::empty();
    let new = |kind: &str, path: &str, options: &CStr| {
        mount(kind, at(path), kind, none, options).unwrap();
    };
    new("tmpfs", "", c"mode=0755");
    for directory in [
        "t",
        "run",
        "tmp",
        "proc",
        "dev/pts",
        "dev/shm",
        "etc/howdy-next",
        USERS,
        LIBEXEC,
        "tools",
        "howdy/share/howdy-next/models",
    ] {
        fs::create_dir_all(at(directory)).unwrap();
    }
    set_mode("tmp", 0o1777);
    set_mode("dev/shm", 0o1777);
    set_mode(USERS, 0o700);
    symlink("pts/ptmx", at("dev/ptmx")).unwrap();
    mount_system();
    for node in ["dev/null", "dev/zero", "dev/full", "dev/urandom", "dev/tty"] {
        fs::write(at(node), "").unwrap();
        mount_bind(Path::new("/").join(node), at(node)).unwrap();
    }
    new("devpts", "dev/pts", c"newinstance,ptmxmode=0666");
    new("proc", "proc", c"");
}

/// Link the tools in `/tools`, and mount the top directories that hold them and the libraries.
fn mount_system() {
    let path = env::var_os("PATH").unwrap();
    let mut files = vec![PathBuf::from("/bin/sh")];
    for tool in TOOLS {
        let found = env::split_paths(&path)
            .find_map(|directory| fs::canonicalize(directory.join(tool)).ok())
            .unwrap_or_else(|| panic!("{tool} is not in PATH"));
        symlink(&found, at("tools").join(tool)).unwrap();
        files.push(found);
    }
    // The libraries of this process, but not the test itself, which can be in a home directory.
    let this = env::current_exe().unwrap();
    let maps = fs::read_to_string("/proc/self/maps").unwrap();
    let mapped = maps
        .lines()
        .filter(|line| line.contains(" r-xp "))
        .filter_map(|line| line.find('/').map(|at| PathBuf::from(&line[at..])));
    files.extend(mapped.filter(|file| *file != this));

    let mut tops: BTreeSet<_> = files
        .iter()
        .filter_map(|file| file.components().nth(1))
        .map(|top| Path::new("/").join(top))
        .collect();
    // Such as /lib64, which the program loader can need.
    let entries = fs::read_dir("/")
        .unwrap()
        .map(|entry| entry.unwrap().path());
    tops.extend(entries.filter(|path| path.is_symlink()));
    for top in tops {
        let target = at(top.file_name().unwrap().to_str().unwrap());
        if let Ok(link) = fs::read_link(&top) {
            symlink(link, target).unwrap();
        } else {
            fs::create_dir(&target).unwrap();
            mount_bind_recursive(&top, target).unwrap();
        }
    }
}

fn enrollment(account: &str) -> String {
    let user: UserName = account.parse().unwrap();
    format!("{USERS}/{}", user.filename())
}

fn populate(stage: &Path) {
    let mut passwd = b"root:x:0:0::/:/bin/sh\nnobody:x:65534:65534::/:/bin/false\n".to_vec();
    for (uid, name) in (1000..).zip(ACCOUNTS) {
        writeln!(passwd, "{name}:x:{uid}:{uid}::/:/bin/sh").unwrap();
    }
    put("etc/passwd", passwd, 0o644);
    put("etc/group", "root:x:0:\nnobody:x:65534:\n", 0o644);
    put("etc/nsswitch.conf", "passwd: files\ngroup: files\n", 0o644);

    let read = |name: &str| fs::read(stage.join(name)).unwrap();
    for name in ["runtime", "helper", "compare", "cli", "pam", "storage"]
        .into_iter()
        .chain(PROGRAMS)
    {
        put(&format!("t/{name}"), read(name), 0o755);
    }
    let helper = format!("{LIBEXEC}/howdy-next-auth-helper");
    put(&helper, read("howdy-next-auth-helper"), 0o4755);
    put("pam_howdy_next.so", read("libpam_howdy_next.so"), 0o755);
    put("lockdown", read("installed_lockdown"), 0o755);

    for (account, mode) in [
        ("ready", 0o600),
        ("root", 0o600),
        ("foreign", 0o600),
        ("public", 0o644),
    ] {
        put(&enrollment(account), "fixture", mode);
    }
    put(&enrollment("empty"), "", 0o600);
    put(&format!("{USERS}/.writers.lock"), "", 0o600);
    chown(at(&enrollment("foreign")), Some(1000), Some(1000)).unwrap();
}

struct Checks {
    failed: Vec<String>,
}

impl Checks {
    fn report(&mut self, label: &str, result: Result<(), String>) {
        match result {
            Ok(()) => println!("pass {label}"),
            Err(detail) => {
                println!("FAIL {label}\n{detail}");
                self.failed.push(label.to_owned());
            }
        }
    }

    /// Run one ignored test in the root. `command` is `VARIABLE=value... program argument...`.
    fn run(&mut self, label: &str, test: &str, command: &str) {
        let output = chroot(&format!("{command} --ignored --exact {test}"))
            .output()
            .unwrap();
        self.report(label, one_passed(output.status.success(), &text(&output)));
    }
}

/// A test that was renamed or filtered out also exits with success.
fn one_passed(success: bool, output: &str) -> Result<(), String> {
    if success && output.contains("1 passed") {
        Ok(())
    } else {
        Err(output.to_owned())
    }
}

/// Words are separated by spaces, without quoting. The environment is empty.
fn chroot(command: &str) -> Command {
    let mut chroot = Command::new("chroot");
    chroot
        .arg(root())
        .args(["/tools/env", "-i", "PATH=/tools"])
        .args(command.split_whitespace());
    chroot
}

fn text(output: &Output) -> String {
    String::from_utf8_lossy(&[&*output.stdout, &*output.stderr].concat()).into_owned()
}

fn helper(checks: &mut Checks) {
    configure("[video]\n");
    checks.run(
        "runtime",
        "tests::installed_root_and_helper_agree",
        "/t/runtime",
    );
    let mut open = |label: &str, account: &str, uid: u32, expected: &str| {
        checks.run(
            label,
            "installed_helper_executable_matrix",
            &format!(
                "HOWDY_NEXT_HELPER_USER={account} HOWDY_NEXT_HELPER_EXPECT={expected} \
                 /tools/setpriv --reuid {uid} --regid {uid} --clear-groups /t/helper"
            ),
        );
    };
    open("helper-root", "root", 0, "ready");
    open("helper-ready", "ready", 1000, "ready");
    open("helper-missing", "missing", 1001, "missing");
    open("helper-empty", "empty", 1002, "invalid");
    open("helper-public", "public", 1003, "invalid");
    open("helper-foreign", "foreign", 1004, "invalid");
    // A private file does not make up for a directory that others may enter.
    set_mode(USERS, 0o750);
    open("helper-open-directory", "ready", 1000, "invalid");
    set_mode(USERS, 0o700);
}

fn worker(checks: &mut Checks, stage: &Path) {
    checks.run(
        "compare-missing-assets",
        "missing_assets_prevent_camera_preparation",
        "/t/compare",
    );
    for model in MODELS {
        let bytes = fs::read(stage.join("dist").join(model)).unwrap();
        put(
            &format!("howdy/share/howdy-next/models/{model}"),
            bytes,
            0o644,
        );
    }
    checks.run(
        "compare-startup",
        "installed_startup_failures_prevent_inference",
        "/t/compare",
    );
    checks.run(
        "compare-missing-camera",
        "installed_worker_reports_a_missing_camera",
        "/t/compare",
    );
    checks.run(
        "preview-privileges",
        "preview::tests::isolated_preview_capture_drops_privileges",
        "/t/cli",
    );
}

fn sessions(checks: &mut Checks, stage: &Path) {
    configure(GOOD_CONFIG);
    for (label, host) in [
        ("pam-session-root", AS_ROOT.to_owned()),
        ("pam-session-user", AS_READY.to_owned()),
        (
            "pam-session-reaping-host",
            format!("EXPECT_HOST_REAP=1 /tools/env --ignore-signal=CHLD {AS_READY}"),
        ),
    ] {
        checks.run(label, "tests::installed_session", &format!("{host} /t/pam"));
    }

    let locales = Command::new("locale").arg("-a").output().unwrap();
    if text(&locales).lines().any(|name| name == "th_TH.utf8") {
        let directory = "howdy/share/locale/th/LC_MESSAGES";
        fs::create_dir_all(at(directory)).unwrap();
        let catalog = fs::read(stage.join("dist/th.mo")).unwrap();
        put(&format!("{directory}/howdy-next.mo"), catalog, 0o644);
        checks.run(
            "pam-thai-message",
            "abi::messages::tests::installed_catalog_translates_messages",
            "LC_ALL=th_TH.UTF-8 /t/pam",
        );
    } else {
        println!("skip pam-thai-message: the th_TH.UTF-8 locale is not generated");
    }
}

/// Classic BPF programs that deny system calls with EPERM.
mod filter {
    /// Offsets in `struct seccomp_data`.
    const NUMBER: u32 = 0;
    const SECOND_ARGUMENT: u32 = 24;

    type Instruction = [u8; 8];

    fn instruction(code: u16, yes: u8, no: u8, value: u32) -> Instruction {
        let mut bytes = [0, 0, yes, no, 0, 0, 0, 0];
        bytes[..2].copy_from_slice(&code.to_ne_bytes());
        bytes[4..].copy_from_slice(&value.to_ne_bytes());
        bytes
    }

    fn load(offset: u32) -> Instruction {
        instruction(0x20, 0, 0, offset)
    }

    /// Skip `yes` instructions if the loaded value is equal, otherwise `no`.
    fn equal(value: u32, yes: u8, no: u8) -> Instruction {
        instruction(0x15, yes, no, value)
    }

    fn finish(action: u32) -> Instruction {
        instruction(0x06, 0, 0, action)
    }

    fn allow() -> Instruction {
        finish(libc::SECCOMP_RET_ALLOW)
    }

    fn deny() -> Instruction {
        finish(libc::SECCOMP_RET_ERRNO | libc::EPERM.cast_unsigned())
    }

    fn number(call: libc::c_long) -> u32 {
        u32::try_from(call).unwrap()
    }

    pub fn one(call: libc::c_long) -> Vec<u8> {
        [load(NUMBER), equal(number(call), 0, 1), deny(), allow()].concat()
    }

    /// Deny nanosleep and any ppoll of one descriptor. Rust polls its three standard descriptors at
    /// startup, on ARM and RISC-V through ppoll, and aborts if denied.
    pub fn waits() -> Vec<u8> {
        [
            load(NUMBER),
            equal(number(libc::SYS_ppoll), 0, 2),
            load(SECOND_ARGUMENT),
            equal(1, 2, 1),
            equal(number(libc::SYS_nanosleep), 1, 0),
            allow(),
            deny(),
        ]
        .concat()
    }
}

fn denied_system_calls(checks: &mut Checks) {
    put("deny.bpf", filter::waits(), 0o644);
    checks.run(
        "pam-denied-waits",
        "tests::denied_host_waits_prevent_launch",
        &format!("{FILTERED} /t/pam"),
    );
    put("deny.bpf", filter::one(libc::SYS_fsync), 0o644);
    checks.run(
        "storage-denied-sync",
        "tests::installed_changes_report_a_failed_sync",
        &format!("{FILTERED} /t/storage"),
    );
    // Without its own filter the worker must stop before the camera delivers a frame.
    put("deny.bpf", filter::one(libc::SYS_seccomp), 0o644);
    let output = chroot(&format!("{FILTERED} /lockdown")).output().unwrap();
    let aborted = output.status.code() == Some(12);
    checks.report(
        "compare-denied-filter",
        aborted.then_some(()).ok_or_else(|| format!("{output:?}")),
    );
}

/// Commands must notice an enrollment they cannot read: `add` before it asks for a label, `list`
/// instead of showing none. `test` only warns.
fn damaged_enrollments(checks: &mut Checks) {
    configure("video.device_path = \"/dev/video9\"\n");
    let damaged = "howdy-next: malformed enrollment data\n";
    let warned = "howdy-next: comparison disabled: malformed enrollment data\n";
    for (label, arguments, start, rest) in [
        ("add-damaged", "add", damaged, ""),
        ("list-damaged", "list", damaged, ""),
        (
            "test-damaged",
            "test --snapshot /tmp/shot.jpg",
            warned,
            "configured camera not found",
        ),
    ] {
        let output = chroot(&format!("/t/howdy-next {arguments} -U ready"))
            .stdin(Stdio::null())
            .output()
            .unwrap();
        let text = text(&output);
        let expected = text
            .strip_prefix(start)
            .is_some_and(|end| end.contains(rest) && rest.is_empty() == end.is_empty());
        let refused = !output.status.success() && expected;
        checks.report(label, refused.then_some(()).ok_or(text));
    }
    configure(GOOD_CONFIG);
}

fn authentication(checks: &mut Checks, stage: &Path) {
    let mut stack = |label: &str, expected: &str, command: &str| {
        checks.run(
            label,
            "abi::tests::installed_module_follows_the_comparison",
            &format!("EXPECT_COMPARE_EXIT={expected} {command}"),
        );
    };
    let compare = format!("{LIBEXEC}/howdy-next-compare");
    let fixture = |code: u8| {
        put(
            &compare,
            format!("{COMPARE_FIXTURE}{code}\nexit 99\n"),
            0o755,
        );
    };

    stack("pam-stack-missing", "missing", "/t/pam");
    stack("pam-ssh-process", "ssh-process", "SSH_CONNECTION= /t/pam");
    stack("pam-ssh-pam", "ssh-pam", "/t/pam");
    // Another account runs a setuid program such as su. The helper would refuse it, so root opens
    // the files.
    stack(
        "pam-setuid-caller",
        "ssh-process",
        "SSH_CONNECTION= /tools/setpriv --ruid 1001 /t/pam",
    );
    configure("[core]\ndisabled = 1\n");
    stack("pam-stack-invalid-config", "invalid-config", "/t/pam");
    configure(GOOD_CONFIG);

    fixture(16);
    stack("pam-stack-invalid-storage", "invalid-storage", "/t/pam");
    fixture(0);
    stack("pam-stack-match", "match", "/t/pam");
    // Both messages, then none.
    for (setting, messages) in [("detection_notice", 2), ("no_confirmation", 0)] {
        configure(&format!("{GOOD_CONFIG}core.{setting} = true\n"));
        stack(
            &format!("pam-{setting}"),
            "match",
            &format!("EXPECT_MESSAGES={messages} /t/pam"),
        );
    }
    configure(GOOD_CONFIG);
    // The real worker must reject the undecodable fixture enrollment.
    let real = fs::read(stage.join("howdy-next-compare")).unwrap();
    put(&compare, real, 0o755);
    stack("pam-real-compare", "invalid-storage", "/t/pam");

    put("verify", VERIFY_FIXTURE, 0o755);
    fixture(0);
    checks.report("pam-prompt-match", prompt("match", &[]));
    fixture(16);
    checks.report(
        "pam-prompt-invalid-storage",
        prompt("invalid-storage", &["fixture-secret", "wrong-secret"]),
    );
}

/// Run the prompt test on a private controlling terminal and give it `answers` in turn. Without any,
/// a match must interrupt the prompt.
fn prompt(expected: &str, answers: &[&str]) -> Result<(), String> {
    let test = "abi::tests::prompt_integration::installed_prompt_token_flow";
    let mut child = chroot(&format!(
        "HOWDY_PAM_CHROOT=1 EXPECT_COMPARE_EXIT={expected} \
         /tools/timeout 60 /tools/script -qec"
    ))
    .arg(format!("/t/pam --nocapture --ignored --exact {test}"))
    .arg("/dev/null")
    .stdin(Stdio::piped())
    .stdout(Stdio::piped())
    .spawn()
    .unwrap();
    // Keep this open: `script` would pass its end on to the terminal.
    let mut input = child.stdin.take().unwrap();
    let mut output = BufReader::new(child.stdout.take().unwrap());
    let mut answers = answers.iter().cycle();
    let mut seen = Vec::new();
    while output.read_until(b':', &mut seen).unwrap() > 0 {
        if seen.ends_with(b"Password:")
            && let Some(answer) = answers.next()
        {
            // A test that already failed no longer reads.
            let _ = writeln!(input, "{answer}");
        }
    }
    let status = child.wait().unwrap();
    one_passed(status.success(), &String::from_utf8_lossy(&seen))
}

/// The packaged release installs with the expected modes, keeps an edited configuration and the
/// enrollments, and refuses a configuration that the programs reject before it changes anything.
fn installer(stage: &Path) -> Result<(), String> {
    let destination = at("staged");
    let xtask = |command: &str| {
        Command::new(stage.join("dist/xtask"))
            .arg(command)
            .env("DESTDIR", &destination)
            .output()
            .unwrap()
    };
    let succeed = |command: &str| {
        let output = xtask(command);
        ensure(output.status.success(), &text(&output))
    };
    let config = destination.join(CONFIG);
    fs::create_dir_all(config.parent().unwrap()).unwrap();
    symlink("/dev/null", &config).unwrap();
    let refused = !xtask("install").status.success() && !destination.join("howdy").exists();
    ensure(refused, "accepted a symlinked config.toml")?;
    fs::remove_dir_all(&destination).unwrap();

    let normal = umask(Mode::from_raw_mode(0o077));
    let installed = succeed("install");
    umask(normal);
    installed?;
    check_modes(&destination)?;

    let packaged = fs::read_to_string(&config).unwrap();
    configure(&packaged);
    // Only the camera is missing from the packaged configuration.
    let output = text(&chroot("/t/howdy-next test").output().unwrap());
    ensure(
        output.starts_with("howdy-next: no camera configured"),
        &output,
    )?;

    let edited = packaged + "# edited\n";
    fs::write(&config, &edited).unwrap();
    let kept = destination.join(USERS).join("kept.bin");
    fs::write(&kept, "kept").unwrap();
    let lock = destination.join(USERS).join(".writers.lock");
    let inode = fs::metadata(&lock).unwrap().ino();
    succeed("install")?;
    let same = fs::metadata(&lock).unwrap().ino() == inode;
    ensure(same, "replaced the inode of .writers.lock")?;
    let unchanged = || {
        let same = fs::read_to_string(&config).is_ok_and(|text| text == edited)
            && fs::read(&kept).is_ok_and(|bytes| bytes == b"kept");
        ensure(same, "changed the configuration or an enrollment")
    };
    unchanged()?;
    fs::rename(&kept, at("tmp/kept.bin")).unwrap();
    check_modes(&destination)?;
    fs::rename(at("tmp/kept.bin"), &kept).unwrap();

    let read = |path: &str| fs::read_to_string(destination.join(path)).unwrap();
    let page = read("howdy/share/man/man1/howdy-next.1");
    let title = page.lines().find(|line| line.starts_with(".TH "));
    ensure(title.is_some_and(has_date), "howdy-next(1) has no date")?;
    let zsh = Command::new(destination.join("howdy/bin/howdy-next"))
        .args(["completions", "zsh"])
        .output()
        .unwrap();
    let same = text(&zsh) == read("howdy/share/zsh/site-functions/_howdy-next");
    ensure(same, "the zsh completions differ from the program")?;

    succeed("uninstall")?;
    unchanged()?;
    let left: Vec<_> = tree(&destination)
        .into_iter()
        .filter(|(path, info)| {
            path.starts_with("howdy/") && !info.is_dir() || path.ends_with(".service.d")
        })
        .collect();
    ensure(left.is_empty(), &format!("not uninstalled: {left:?}"))
}

fn ensure(condition: bool, message: &str) -> Result<(), String> {
    condition.then_some(()).ok_or_else(|| message.to_owned())
}

fn has_date(title: &str) -> bool {
    title
        .split('"')
        .flat_map(str::split_whitespace)
        .any(|word| {
            word.len() == 10
                && word.bytes().enumerate().all(|(index, byte)| match index {
                    4 | 7 => byte == b'-',
                    _ => byte.is_ascii_digit(),
                })
        })
}

/// Everything below `base`, by its path from there.
fn tree(base: &Path) -> BTreeMap<String, fs::Metadata> {
    let mut found = BTreeMap::new();
    let mut directories = vec![base.to_owned()];
    while let Some(directory) = directories.pop() {
        for entry in fs::read_dir(directory).unwrap() {
            let path = entry.unwrap().path();
            let info = fs::symlink_metadata(&path).unwrap();
            if info.is_dir() {
                directories.push(path.clone());
            }
            let name = path.strip_prefix(base).unwrap().to_str().unwrap();
            found.insert(name.to_owned(), info);
        }
    }
    found
}

fn check_modes(base: &Path) -> Result<(), String> {
    let line = |path: &str, mode: u32| format!("{path} {mode:o}");
    let actual: Vec<_> = tree(base)
        .iter()
        .map(|(path, info)| (path, info.is_dir(), info.mode() & 0o7777))
        .filter(|(_, directory, mode)| !directory || *mode != 0o755)
        .map(|(path, _, mode)| line(path, mode))
        .collect();
    let mut expected = INSTALLED.map(|(path, mode)| line(path, mode));
    expected.sort_unstable();
    ensure(
        actual == expected,
        &format!("expected {expected:#?}\ngot {actual:#?}"),
    )
}

/// The module exports exactly the six Linux-PAM hooks.
fn exports(stage: &Path) -> Result<(), String> {
    let output = Command::new("nm")
        .args(["-D", "--defined-only", "-f", "posix"])
        .arg(stage.join("libpam_howdy_next.so"))
        .output()
        .unwrap();
    let text = text(&output);
    let mut names: Vec<_> = text
        .lines()
        .filter_map(|line| line.split_whitespace().next())
        .collect();
    names.sort_unstable();
    let hooks = [
        "pam_sm_acct_mgmt",
        "pam_sm_authenticate",
        "pam_sm_chauthtok",
        "pam_sm_close_session",
        "pam_sm_open_session",
        "pam_sm_setcred",
    ];
    ensure(names == hooks, &text)
}
