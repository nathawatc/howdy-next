//! Linux-PAM module. The caller retains both verified files through authentication.

mod abi;
mod child;
mod compare;
mod eligibility;
mod input;
mod lid;
mod native;
mod spawn;

pub use eligibility::{EligibleSession, Unavailable};

use child::Child;
use howdy_next_config::Config;
use howdy_next_files::{AUTH_HELPER, UserName};
use howdy_next_runtime::{OPEN_COMMAND, Receiver, RuntimeFiles};
use rustix::event::{PollFd, PollFlags, Timespec, poll};
use std::{
    ffi::CStr,
    io,
    time::{Duration, Instant},
};

#[derive(Debug)]
pub struct Session {
    config: Config,
    files: RuntimeFiles,
}

impl Session {
    /// Construct a fresh session, never reusing handles from a previous authentication.
    ///
    /// # Errors
    /// Fails if runtime access, the helper protocol or configuration validation fails.
    pub fn load(name: &CStr, log: impl FnMut(&str)) -> io::Result<Self> {
        let user = name.to_str().ok().and_then(|s| s.parse::<UserName>().ok());
        let files = if rustix::process::geteuid().is_root() {
            // PAM's target need not be the real UID that the helper authorizes.
            RuntimeFiles::open(user.as_ref())?
        } else {
            if user.is_none() {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "invalid helper account",
                ));
            }
            open_through_helper(
                AUTH_HELPER,
                &[OPEN_COMMAND, name],
                Instant::now() + Duration::from_secs(10),
                log,
            )?
        };
        let bytes = files.config.read()?;
        let config =
            Config::parse(&bytes).map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
        Ok(Self { config, files })
    }
}

fn open_through_helper(
    path: &CStr,
    args: &[&CStr],
    deadline: Instant,
    mut log: impl FnMut(&str),
) -> io::Result<RuntimeFiles> {
    let (rx, socket) = Receiver::pair()?;
    preflight(&socket)?;
    let pidfd = spawn::spawn(path, args, &socket)?;
    drop(socket);
    let child = Child::track(pidfd)?;
    let result = rx.receive(deadline);
    // Only the private message and EOF decide the result, even on a reaping PAM host.
    if let Err(e) = child.finish(result.is_ok().then_some(deadline)) {
        log(&format!("authentication helper: {e}"));
    }
    result
}

// Establish the required host wait before either child exists.
fn preflight(socket: &std::os::fd::OwnedFd) -> io::Result<()> {
    rustix::io::retry_on_intr(|| {
        poll(
            &mut [PollFd::new(socket, PollFlags::IN)],
            Some(&Timespec::default()),
        )
    })?;
    Ok(())
}

#[cfg(test)]
mod tests;
