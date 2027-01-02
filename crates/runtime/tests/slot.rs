//! Separate from the unit tests: a concurrent fork briefly holds their sockets open.
use howdy_next_runtime::{Receiver, SOCKET_FD};
use std::{env, path::PathBuf, process::Command};

#[test]
fn pairs_leave_the_child_slot_free() {
    // Rerun with descriptor 3 closed, so an unmoved socket would land on it.
    if env::var_os("HOWDY_NEXT_TEST_FREE_SLOT").is_none() {
        let status = Command::new("/bin/sh")
            .args(["-c", r#"exec "$0" 3>&-"#])
            .arg(env::current_exe().unwrap())
            .env("HOWDY_NEXT_TEST_FREE_SLOT", "1")
            .status()
            .unwrap();
        assert!(status.success());
        return;
    }
    let slot = PathBuf::from(format!("/proc/self/fd/{SOCKET_FD}"));
    assert!(!slot.exists());
    let _pair = Receiver::pair().unwrap();
    assert!(!slot.exists());
}
