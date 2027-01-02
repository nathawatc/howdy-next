//! Separate from the unit tests: this takes over the process's standard input.
use howdy_next_files::above_stdio;
use rustix::io::{FdFlags, fcntl_getfd};
use std::{
    os::fd::{AsRawFd, FromRawFd, OwnedFd},
    path::Path,
};

#[test]
#[expect(unsafe_code, reason = "claim standard descriptors as low ones")]
fn low_descriptors_move_above_standard_streams() {
    // SAFETY: this is the only test in the process and nothing else uses descriptor 0.
    let low = unsafe { OwnedFd::from_raw_fd(0) };
    // Free descriptor 2 as well, or no low slot would be left to pick by mistake.
    let stderr = rustix::io::fcntl_dupfd_cloexec(std::io::stderr(), 3).unwrap();
    // SAFETY: nothing writes to standard error until it is restored below.
    drop(unsafe { OwnedFd::from_raw_fd(2) });
    let moved = above_stdio(low);
    rustix::stdio::dup2_stderr(&stderr).unwrap();
    let moved = moved.unwrap();
    assert!(moved.as_raw_fd() > 2);
    assert!(fcntl_getfd(&moved).unwrap().contains(FdFlags::CLOEXEC));
    assert!(!Path::new("/proc/self/fd/0").exists());
}
