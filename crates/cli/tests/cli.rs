use nix::unistd::Uid;
use std::process::Command;

#[test]
fn unprivileged_commands_fail_closed_before_identity_or_storage() {
    if Uid::effective().is_root() {
        return;
    }
    for args in [
        &["list", "--user", "alice"][..],
        &["add", "--user", "alice", "-y"],
        &["remove", "--user", "alice", "-y", "0"],
        &["clear", "--user", "alice", "-y"],
        &["test"],
    ] {
        let output = Command::new(env!("CARGO_BIN_EXE_howdy-next"))
            .env_clear()
            .args(args)
            .output()
            .unwrap();
        assert!(!output.status.success(), "{args:?}: {output:?}");
        assert!(
            String::from_utf8_lossy(&output.stderr).contains("requires a root session"),
            "{args:?}: {output:?}"
        );
    }
}
