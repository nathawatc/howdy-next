//! The hardening order: tracing off, limits, open every file and the camera, drop privileges, filter.
//! Capture and `RTen` start last, because their threads must inherit all of it.
use crate::{filter, privileges};
use howdy_next_runtime::Verdict;
use howdy_next_vision::{Assets, Pipeline};
use rustix::net::{SendFlags, send};
use std::{
    env,
    io::{self, Write},
    time::Duration,
};

/// Explain a startup failure to PAM's private log. Call only before the syscall filter,
/// which kills the process on any send.
pub fn report(stage: &str, error: &dyn std::error::Error) {
    // Only a diagnostic socket can receive this; never block on inherited stderr.
    let line = format!("howdy-next-compare: {stage}: {error}");
    let _ = send(
        io::stderr(),
        line.as_bytes(),
        SendFlags::DONTWAIT | SendFlags::NOSIGNAL,
    );
}

/// Like [`report`], but usable under the syscall filter, which allows write and not send.
pub fn report_filtered(text: &str) {
    // One write is one datagram, and PAM reads only the first.
    let _ = io::stderr().write_all(text.as_bytes());
}

fn abort(stage: &str, error: &dyn std::error::Error) -> Verdict {
    report(stage, error);
    Verdict::Abort
}

/// Give `RTen` one thread per physical core. The filter would hide the cores from it later, and
/// it would use every logical CPU. Each thread reserves about 65 MiB of `RLIMIT_AS`, and more
/// than eight were slower on an 8-core CPU.
#[expect(
    unsafe_code,
    reason = "RTen reads its thread count from the environment"
)]
fn set_threads() -> u64 {
    let threads = num_cpus::get_physical().min(num_cpus::get()).clamp(1, 8);
    // SAFETY: privileges::protect just verified that this is the only thread.
    unsafe { env::set_var("RTEN_NUM_THREADS", threads.to_string()) };
    threads as u64
}

pub fn run<I, E, D, S>(
    load: impl FnOnce() -> Result<(Duration, I), Verdict>,
    decode: impl FnOnce(I) -> Result<E, Verdict>,
    prepare: impl FnOnce(E) -> Result<D, Verdict>,
    stream: impl FnOnce(D) -> Result<S, Verdict>,
    scan: impl FnOnce(S, Pipeline, Duration) -> Verdict,
) -> Verdict {
    let start = || {
        privileges::protect().map_err(|error| abort("tracing", &error))?;
        let threads = set_threads();
        let (timeout, input) = load()?;
        privileges::limits(timeout, threads).map_err(|error| abort("limits", &error))?;
        let enrollment = decode(input)?;
        let assets = Assets::installed().map_err(|error| abort("assets", &error))?;
        let device = prepare(enrollment)?;
        privileges::drop_privileges().map_err(|error| abort("credentials", &error))?;
        filter::install().map_err(|error| abort("seccomp", &error))?;
        // The models load while the camera delivers its first frame.
        let stream = stream(device)?;
        let pipeline = assets.into_pipeline().map_err(|error| {
            report_filtered(&format!("howdy-next-compare: models: {error}"));
            Verdict::Abort
        })?;
        Ok((stream, pipeline, timeout))
    };
    match start() {
        Ok((stream, pipeline, timeout)) => scan(stream, pipeline, timeout),
        Err(status) => status,
    }
}
