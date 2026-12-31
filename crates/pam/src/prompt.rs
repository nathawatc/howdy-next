//! One password request races one supervised comparison. PAM stays on the caller.
//!
//! - Only a matching comparison returns `PAM_SUCCESS`. A password alone returns `PAM_IGNORE`, so a
//!   later module must check it.
//! - A password that arrives first cancels the comparison.
//! - Only a match may interrupt the terminal prompt or press Enter, and it presses Enter once.
use super::{
    Pam,
    messages::{Message, password_prompt},
};
use crate::{
    compare::{Comparison, Outcome},
    input::Submitter,
    native::Terminal,
};
use howdy_next_runtime::Verdict;
use pam_sys2 as pam;
use std::{
    ffi::{CStr, c_char},
    io,
    sync::{
        Condvar, Mutex,
        atomic::{AtomicBool, Ordering},
    },
    thread,
    time::Duration,
};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Workaround {
    Off,
    Native,
    Input,
    NativeInput,
}

impl Workaround {
    const fn fallback_to_input(self, failure: io::ErrorKind) -> bool {
        // Never send Enter to another native prompt already using this session.
        matches!(self, Self::NativeInput) && !matches!(failure, io::ErrorKind::WouldBlock)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) struct Options {
    mode: Workaround,
    use_first_pass: bool,
}

impl Options {
    #[expect(unsafe_code, reason = "read Linux-PAM's counted module arguments")]
    pub(super) unsafe fn parse(count: i32, argv: *mut *const c_char) -> Self {
        let mut options = Self {
            mode: Workaround::Off,
            use_first_pass: false,
        };
        if argv.is_null() || count <= 0 {
            return options;
        }
        // SAFETY: the module ABI supplies count readable slots for this invocation.
        let arguments = unsafe { std::slice::from_raw_parts(argv, count.cast_unsigned() as usize) };
        let mut mode = None;
        for &arg in arguments {
            if arg.is_null() {
                continue;
            }
            // SAFETY: non-null PAM argument slots point to live, terminated strings.
            let bytes = unsafe { CStr::from_ptr(arg) }.to_bytes();
            // Honor Linux-PAM's no-prompt option even after the selected workaround.
            if bytes == b"use_first_pass" || bytes.starts_with(b"use_first_pass=") {
                options.use_first_pass = true;
            }
            if mode.is_none()
                && let Some(value) = bytes.strip_prefix(b"workaround=")
            {
                mode = Some(match value {
                    b"native" => Workaround::Native,
                    b"input" => Workaround::Input,
                    b"native-input" => Workaround::NativeInput,
                    _ => Workaround::Off,
                });
            }
        }
        options.mode = mode.unwrap_or(Workaround::Off);
        options
    }
}

#[derive(Default)]
struct State {
    compared: bool,
    active: bool,
}

#[derive(Default)]
pub(super) struct Progress {
    state: Mutex<State>,
    changed: Condvar,
    returned: AtomicBool,
    cancel_native: AtomicBool,
}

impl Progress {
    pub(super) fn active(&self, active: bool) {
        self.state.lock().unwrap().active = active;
        self.changed.notify_all();
    }

    fn returned(&self) -> bool {
        let mut state = self.state.lock().unwrap();
        self.returned.store(true, Ordering::Release);
        state.active = false;
        let first = !state.compared;
        drop(state);
        self.changed.notify_all();
        first
    }

    fn compared(
        &self,
        matched: bool,
        submit: Option<impl FnOnce() -> io::Result<()>>,
    ) -> io::Result<()> {
        let mut state = self.state.lock().unwrap();
        state.compared = true;
        self.changed.notify_all();
        if !matched || self.returned.load(Ordering::Acquire) {
            return Ok(());
        }
        let Some(submit) = submit else {
            self.cancel_native.store(true, Ordering::Release);
            return Ok(());
        };
        // Claim and commit in one critical section. No claim survives across prompts,
        // no retry can send a second Enter, and no external I/O holds the lock.
        state = self
            .changed
            .wait_while(state, |s| {
                !s.active && !self.returned.load(Ordering::Acquire)
            })
            .unwrap();
        if !state.active {
            return Ok(());
        }
        drop(state);
        submit()?;
        let (_guard, timeout) = self
            .changed
            .wait_timeout_while(
                self.state.lock().unwrap(),
                Duration::from_millis(100),
                |_| !self.returned.load(Ordering::Acquire),
            )
            .unwrap();
        if timeout.timed_out() {
            return Err(io::ErrorKind::TimedOut.into());
        }
        Ok(())
    }
}

impl Pam<'_> {
    #[expect(unsafe_code, reason = "PAM_TTY is a borrowed C string")]
    fn terminal(&self) -> io::Result<Terminal> {
        let item = self
            .item(pam::PAM_TTY)
            .map_err(|_| io::Error::other("PAM_TTY lookup failed"))?;
        if item.is_null() {
            return Err(io::Error::other("no PAM_TTY"));
        }
        // SAFETY: no other PAM calls occur until the item has been consumed.
        Terminal::open(unsafe { CStr::from_ptr(item.cast()) })
    }

    fn configure(&self, mode: Workaround) -> Result<Option<Backend>, i32> {
        if mode == Workaround::Off || !self.item(pam::PAM_AUTHTOK)?.is_null() {
            return Ok(None);
        }
        if matches!(mode, Workaround::Native | Workaround::NativeInput) {
            match self.terminal() {
                Ok(terminal) => return Ok(Some(Backend::Native(terminal))),
                Err(error) => {
                    self.log(
                        libc::LOG_INFO,
                        &format!("Native prompt unavailable: {error}"),
                    );
                    if !mode.fallback_to_input(error.kind()) {
                        return Ok(None);
                    }
                }
            }
        }
        match Submitter::open() {
            Ok(device) => Ok(Some(Backend::Input(device))),
            Err(error) => {
                self.log(
                    libc::LOG_WARNING,
                    &format!("Input prompt unavailable: {error}"),
                );
                Ok(None)
            }
        }
    }

    pub(super) fn coordinate(
        &self,
        comparison: Comparison,
        options: Options,
        silent: bool,
        confirm: Option<&CStr>,
    ) -> i32 {
        let mut diagnostics = Vec::new();
        let (terminal, input) = match self.configure(options.mode) {
            Err(_) => return pam::PAM_SYSTEM_ERR,
            Ok(None) => {
                let outcome = comparison.wait(|text| diagnostics.push(text.to_owned()));
                self.diagnose(&diagnostics, outcome);
                return self.report(outcome, silent, confirm);
            }
            // As with pam_get_authtok, a requested password with no first pass fails immediately.
            Ok(Some(backend)) if options.use_first_pass => {
                if let Backend::Native(tty) = backend
                    && tty.release().is_err()
                {
                    return pam::PAM_SYSTEM_ERR;
                }
                return pam::PAM_AUTH_ERR;
            }
            Ok(Some(Backend::Native(terminal))) => (Some(terminal), None),
            Ok(Some(Backend::Input(device))) => (None, Some(device)),
        };
        match self.race(comparison, terminal, input, &mut diagnostics) {
            Ok(Decision::Compare(outcome)) => {
                self.diagnose(&diagnostics, outcome);
                self.report(outcome, silent, confirm)
            }
            other => {
                self.diagnose(&diagnostics, Outcome::Verdict(Verdict::Abort));
                match other {
                    Ok(Decision::Password(status)) => status,
                    _ => pam::PAM_SYSTEM_ERR,
                }
            }
        }
    }

    fn diagnose(&self, messages: &[String], outcome: Outcome) {
        // After a match these are the end report or a leftover prompt, not a failure.
        let priority = if outcome == Outcome::Verdict(Verdict::Match) {
            libc::LOG_NOTICE
        } else {
            libc::LOG_ERR
        };
        for message in messages {
            self.log(priority, message);
        }
    }

    fn race(
        &self,
        comparison: Comparison,
        terminal: Option<Terminal>,
        input: Option<Submitter>,
        diagnostics: &mut Vec<String>,
    ) -> Result<Decision, i32> {
        race_with(comparison, input, diagnostics, |progress| {
            self.collect_password(terminal, progress)
        })
    }

    fn collect_password(&self, terminal: Option<Terminal>, progress: &Progress) -> Result<(), i32> {
        let prompt = password_prompt();
        let Some(tty) = terminal else {
            return self.send(Message::Password(progress), &prompt);
        };
        let mut bytes = tty
            .password(&prompt, &progress.cancel_native)
            .map_err(|status| {
                if status == pam::PAM_SYSTEM_ERR {
                    self.log(libc::LOG_ERR, "Password terminal cleanup failed");
                }
                terminal_failure(status)
            })?;
        bytes.push(0);
        self.set_token(CStr::from_bytes_with_nul(&bytes).map_err(|_| pam::PAM_SYSTEM_ERR)?)
    }
}

/// A terminal that keeps its hidden settings overrides even a match. Other failures do not.
const fn terminal_failure(status: i32) -> i32 {
    if status == pam::PAM_SYSTEM_ERR {
        status
    } else {
        pam::PAM_AUTHTOK_ERR
    }
}

fn race_with(
    comparison: Comparison,
    mut input: Option<Submitter>,
    diagnostics: &mut Vec<String>,
    collect: impl FnOnce(&Progress) -> Result<(), i32> + std::panic::UnwindSafe,
) -> Result<Decision, i32> {
    let progress = Progress::default();
    thread::scope(|scope| {
        let worker = thread::Builder::new()
            .spawn_scoped(scope, || {
                let outcome = comparison.wait_until(Some(&progress.returned), |text| {
                    diagnostics.push(text.to_owned());
                });
                let submit = input.as_mut().map(|device| move || device.submit());
                if let Err(error) =
                    progress.compared(outcome == Outcome::Verdict(Verdict::Match), submit)
                {
                    diagnostics.push(format!("Input prompt submission failed: {error}"));
                }
                outcome
            })
            .map_err(|_| pam::PAM_SYSTEM_ERR)?;
        let status = std::panic::catch_unwind(|| collect(&progress));
        let password_first = progress.returned();
        let outcome = worker.join().map_err(|_| pam::PAM_SYSTEM_ERR)?;
        Ok(decide(
            password_first,
            status
                .map_err(|_| pam::PAM_SYSTEM_ERR)?
                .err()
                .unwrap_or(pam::PAM_SUCCESS),
            outcome,
        ))
    })
}

#[derive(Debug, PartialEq, Eq)]
enum Decision {
    Password(i32),
    Compare(Outcome),
}

const fn decide(password_first: bool, status: i32, outcome: Outcome) -> Decision {
    match (password_first, status, outcome) {
        (_, pam::PAM_SYSTEM_ERR | pam::PAM_INCOMPLETE, _) => Decision::Password(status),
        (false, _, Outcome::Verdict(Verdict::Match)) => Decision::Compare(outcome),
        (_, pam::PAM_SUCCESS, _) => Decision::Password(pam::PAM_IGNORE),
        (true, _, _) => Decision::Password(status),
        (false, _, _) => Decision::Compare(outcome),
    }
}

enum Backend {
    Native(Terminal),
    Input(Submitter),
}

#[cfg(test)]
#[path = "prompt_tests.rs"]
mod tests;
