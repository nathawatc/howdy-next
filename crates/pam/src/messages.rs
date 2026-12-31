use super::{Pam, prompt::Progress};
use crate::compare::Outcome;
use howdy_next_runtime::Verdict;
use pam_sys2 as pam;
use std::{
    borrow::Cow,
    ffi::{CStr, CString, c_char, c_void},
    ptr, slice,
};
use zeroize::Zeroize;

#[derive(Clone, Copy)]
pub(super) enum Message<'a> {
    Notice,
    Error,
    Password(&'a Progress),
}

impl Pam<'_> {
    pub(super) fn notice(&self, silent: bool) {
        if !silent
            && self
                .send(Message::Notice, &translate(c"Starting face verification"))
                .is_err()
        {
            self.log(libc::LOG_ERR, "Unable to show the detection notice");
        }
    }

    /// Name the user in `confirm` after a match. Failing to show it never revokes the match.
    pub(super) fn report(&self, outcome: Outcome, silent: bool, confirm: Option<&CStr>) -> i32 {
        match outcome {
            Outcome::Verdict(Verdict::Match) => {
                if let Some(name) = confirm
                    && !silent
                {
                    let text = insert(translate(c"Face matched user {}"), name.to_bytes());
                    if self.send(Message::Notice, &text).is_err() {
                        self.log(libc::LOG_WARNING, "Unable to show the confirmation");
                    }
                }
            }
            Outcome::Verdict(Verdict::Timeout) => {
                self.error(silent, c"Face verification timed out", None);
            }
            Outcome::Verdict(Verdict::TooDark) => {
                self.error(silent, c"Camera image is too dark for detection", None);
            }
            Outcome::Unknown(code) => self.error(silent, c"Unknown error: {}", Some(code)),
            _ => (),
        }
        let (priority, line) = summary(outcome);
        self.log(priority, &line);
        if outcome == Outcome::Verdict(Verdict::Match) {
            pam::PAM_SUCCESS
        } else {
            pam::PAM_AUTH_ERR
        }
    }

    fn error(&self, silent: bool, msgid: &CStr, code: Option<u8>) {
        if silent {
            return;
        }
        let mut text = translate(msgid);
        if let Some(code) = code {
            text = insert(text, code.to_string().as_bytes());
        }
        if let Err(status) = self.send(Message::Error, &text) {
            self.log(
                libc::LOG_WARNING,
                &format!("Could not send PAM status message: {status}"),
            );
        }
    }

    #[expect(
        unsafe_code,
        reason = "call the current PAM conversation and discard its reply"
    )]
    pub(super) fn send(&self, kind: Message<'_>, text: &CStr) -> Result<(), i32> {
        let conv = self.conversation()?;
        let callback = conv.conv.ok_or(pam::PAM_SYSTEM_ERR)?;
        let message = pam::pam_message {
            msg_style: match kind {
                Message::Notice => pam::PAM_TEXT_INFO,
                Message::Error => pam::PAM_ERROR_MSG,
                Message::Password(_) => pam::PAM_PROMPT_ECHO_OFF,
            },
            msg: text.as_ptr(),
        };
        let mut input = &raw const message;
        let mut reply = ptr::null_mut();
        // Never replace PAM_CONV: Linux-PAM also passes its appdata to PAM_FAIL_DELAY.
        if let Message::Password(progress) = kind {
            progress.active(true);
        }
        // SAFETY: one live message and writable response slot, with the current callback's data.
        let status = unsafe { callback(1, &raw mut input, &raw mut reply, conv.appdata_ptr) };
        let result = if let Message::Password(progress) = kind {
            progress.active(false);
            match status {
                pam::PAM_CONV_AGAIN => Err(pam::PAM_INCOMPLETE),
                // SAFETY: success transfers one response with an optional terminated secret.
                pam::PAM_SUCCESS if !reply.is_null() => unsafe {
                    if (*reply).resp.is_null() {
                        Err(pam::PAM_AUTHTOK_ERR)
                    } else {
                        self.set_token(CStr::from_ptr((*reply).resp))
                    }
                },
                _ => Err(pam::PAM_AUTHTOK_ERR),
            }
        } else if status == pam::PAM_SUCCESS {
            Ok(())
        } else {
            Err(status)
        };
        // SAFETY: a one-message conversation transfers at most one response.
        unsafe { discard(reply, |memory| libc::free(memory)) };
        result
    }

    #[expect(
        unsafe_code,
        reason = "Linux-PAM copies the secret into the current transaction"
    )]
    pub(super) fn set_token(&self, secret: &CStr) -> Result<(), i32> {
        // SAFETY: PAM copies the live C string; only the caller thread accesses the handle.
        let status =
            unsafe { pam::pam_set_item(self.0.as_ptr(), pam::PAM_AUTHTOK, secret.as_ptr().cast()) };
        if status == pam::PAM_SUCCESS {
            Ok(())
        } else {
            Err(pam::PAM_SYSTEM_ERR)
        }
    }
}

/// The log priority and line of an outcome.
fn summary(outcome: Outcome) -> (i32, Cow<'static, str>) {
    let (priority, line) = match outcome {
        Outcome::Verdict(verdict) => match verdict {
            Verdict::Match => (libc::LOG_INFO, "Face verification succeeded"),
            Verdict::NoModel => (
                libc::LOG_NOTICE,
                "Face verification unavailable: no enrolled face model",
            ),
            Verdict::Timeout => (libc::LOG_ERR, "Face verification timed out"),
            Verdict::Abort => (libc::LOG_ERR, "Face verification aborted"),
            Verdict::TooDark => (
                libc::LOG_ERR,
                "Face verification failed: camera image too dark",
            ),
            Verdict::InvalidDevice => (
                libc::LOG_ERR,
                "Face verification failed: cannot open or read the configured camera",
            ),
            Verdict::InvalidStorage => (
                libc::LOG_ERR,
                "Face verification failed: invalid enrollment storage",
            ),
        },
        Outcome::Unknown(code) => {
            let line = format!("Face verification failed: unknown error ({code})");
            return (libc::LOG_ERR, line.into());
        }
        Outcome::Signal(signal) => return (libc::LOG_ERR, signal_message(signal).into()),
    };
    (priority, line.into())
}

#[expect(
    unsafe_code,
    reason = "release a single malloc-owned PAM conversation response"
)]
unsafe fn discard(reply: *mut pam::pam_response, mut free: impl FnMut(*mut c_void)) {
    if !reply.is_null() {
        // SAFETY: the caller transfers one malloc-owned response with an optional writable
        // C string. Never pass a PAM-owned authentication token here.
        unsafe {
            let secret = (*reply).resp;
            if !secret.is_null() {
                wipe(secret);
                free(secret.cast());
            }
            free(reply.cast());
        }
    }
}

#[expect(unsafe_code, reason = "clear a C string in place")]
unsafe fn wipe(secret: *mut c_char) {
    // SAFETY: the caller exclusively owns this live, writable C string.
    unsafe { slice::from_raw_parts_mut(secret.cast::<u8>(), libc::strlen(secret)) }.zeroize();
}

fn insert(template: CString, value: &[u8]) -> CString {
    // Keep the locale's encoding and treat all but the first literal {} as data.
    let mut bytes = template.into_bytes();
    if let Some(index) = bytes.windows(2).position(|pair| pair == b"{}") {
        bytes.splice(index..index + 2, value.iter().copied());
    }
    CString::new(bytes).expect("codes and C strings contain no NUL")
}

#[expect(
    unsafe_code,
    reason = "glibc libintl.h and string.h interfaces absent from libc"
)]
unsafe extern "C" {
    fn bindtextdomain(domain: *const c_char, directory: *const c_char) -> *mut c_char;
    fn dgettext(domain: *const c_char, msgid: *const c_char) -> *mut c_char;
    fn sigdescr_np(signal: i32) -> *const c_char;
}

#[expect(unsafe_code, reason = "read a static glibc signal description")]
fn signal_message(signal: i32) -> String {
    // SAFETY: glibc returns null or a static, NUL-terminated description.
    unsafe {
        let description = sigdescr_np(signal);
        if description.is_null() {
            return format!("Child killed by signal {signal}");
        }
        let description = CStr::from_ptr(description).to_string_lossy();
        format!("Child killed by signal {description} ({signal})")
    }
}

const DOMAIN: &CStr = c"howdy-next";

#[expect(unsafe_code, reason = "find catalogs under a custom install prefix")]
fn translate(msgid: &CStr) -> CString {
    // SAFETY: glibc copies both live C strings. This changes only our own domain; on failure
    // the lookup falls back to the default directory or the original message.
    unsafe { bindtextdomain(DOMAIN.as_ptr(), howdy_next_files::LOCALE_DIR.as_ptr()) };
    catalog(DOMAIN, msgid)
}

pub(super) fn password_prompt() -> CString {
    catalog(c"Linux-PAM", c"Password: ")
}

#[expect(
    unsafe_code,
    reason = "look up the installed domain without changing the host domain"
)]
fn catalog(domain: &CStr, msgid: &CStr) -> CString {
    let _locale = MessageLocale::enter();
    // SAFETY: both inputs are live C strings. Copy the catalog entry or original msgid
    // before restoring the caller's locale and invoking application code.
    unsafe { CStr::from_ptr(dgettext(domain.as_ptr(), msgid.as_ptr())).to_owned() }
}

struct MessageLocale {
    previous: libc::locale_t,
    active: libc::locale_t,
}

impl MessageLocale {
    #[expect(
        unsafe_code,
        reason = "select only the thread's message and encoding categories"
    )]
    fn enter() -> Option<Self> {
        // SAFETY: duplicate the borrowed thread locale. newlocale consumes the duplicate
        // only on success; no locale is freed while installed on the thread.
        unsafe {
            let previous = libc::uselocale(ptr::null_mut());
            if previous.is_null() {
                return None;
            }
            let base = libc::duplocale(previous);
            if base.is_null() {
                return None;
            }
            let mask = libc::LC_MESSAGES_MASK | libc::LC_CTYPE_MASK;
            let active = libc::newlocale(mask, c"".as_ptr(), base);
            if active.is_null() {
                libc::freelocale(base);
                return None;
            }
            if libc::uselocale(active).is_null() {
                libc::freelocale(active);
                return None;
            }
            Some(Self { previous, active })
        }
    }
}

impl Drop for MessageLocale {
    #[expect(
        unsafe_code,
        reason = "restore the caller's thread locale before releasing ours"
    )]
    fn drop(&mut self) {
        // SAFETY: the guard cannot cross threads. Never free a still-active locale.
        unsafe {
            if !libc::uselocale(self.previous).is_null() {
                libc::freelocale(self.active);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Unavailable;
    use std::{cell::RefCell, ffi::c_void, fs, ptr::NonNull};

    #[test]
    fn unknown_code_replaces_only_the_first_literal_placeholder() {
        for (template, expected) in [
            (c"Unknown error: {}", c"Unknown error: 255"),
            (c"\xff%s {} {}", c"\xff%s 255 {}"),
            (c"no placeholder", c"no placeholder"),
        ] {
            assert_eq!(insert(template.to_owned(), b"255").as_c_str(), expected);
        }
    }

    #[test]
    #[expect(unsafe_code, reason = "inspect an owned C string after wiping")]
    fn wiping_clears_every_byte_before_release() {
        let mut secret = *b"secret\0tail";
        // SAFETY: the local buffer is terminated, writable and exclusively borrowed.
        unsafe { wipe(secret.as_mut_ptr().cast()) };
        assert_eq!(&secret, b"\0\0\0\0\0\0\0tail");
    }

    #[test]
    #[expect(unsafe_code, reason = "inspect the reply in place of freeing it")]
    fn a_reply_is_wiped_before_it_is_freed() {
        let mut secret = *b"secret\0";
        let mut reply = pam::pam_response {
            resp: secret.as_mut_ptr().cast(),
            resp_retcode: 0,
        };
        let (secret_at, reply_at) = (reply.resp.cast(), (&raw mut reply).cast());
        let mut freed = Vec::new();
        // SAFETY: both buffers are live, and the replacement for free only records them.
        unsafe {
            discard(&raw mut reply, |memory: *mut c_void| {
                if memory == secret_at {
                    assert_eq!(*memory.cast::<[u8; 7]>(), [0; 7]);
                }
                freed.push(memory);
            });
        }
        assert_eq!(freed, [secret_at, reply_at]);
    }

    #[test]
    fn each_outcome_has_its_own_log_line() {
        for (outcome, priority, text) in [
            (
                Outcome::Verdict(Verdict::Match),
                libc::LOG_INFO,
                "succeeded",
            ),
            (
                Outcome::Verdict(Verdict::NoModel),
                libc::LOG_NOTICE,
                "no enrolled face model",
            ),
            (
                Outcome::Verdict(Verdict::Timeout),
                libc::LOG_ERR,
                "timed out",
            ),
            (Outcome::Verdict(Verdict::Abort), libc::LOG_ERR, "aborted"),
            (
                Outcome::Verdict(Verdict::TooDark),
                libc::LOG_ERR,
                "too dark",
            ),
            (
                Outcome::Verdict(Verdict::InvalidDevice),
                libc::LOG_ERR,
                "configured camera",
            ),
            (
                Outcome::Verdict(Verdict::InvalidStorage),
                libc::LOG_ERR,
                "enrollment storage",
            ),
            (Outcome::Unknown(99), libc::LOG_ERR, "unknown error (99)"),
            (
                Outcome::Signal(libc::SIGTERM),
                libc::LOG_ERR,
                "Terminated (15)",
            ),
        ] {
            let (actual, line) = summary(outcome);
            assert_eq!(actual, priority, "{line}");
            assert!(line.contains(text), "{line}");
        }
    }

    #[test]
    fn catalogs_translate_every_message() {
        // Every message in the code above the tests.
        let (code, _) = include_str!("messages.rs")
            .split_once("#[cfg(test)]")
            .unwrap();
        let ids: Vec<_> = ["translate(", "self.error("]
            .iter()
            .flat_map(|call| code.split(call).skip(1))
            // The formatter puts the arguments of a long call on their own lines.
            .filter_map(|rest| {
                let rest = rest.trim_start().trim_start_matches("silent,");
                rest.trim_start().strip_prefix("c\"")?.split('"').next()
            })
            .collect();
        assert_eq!(ids.len(), 5);
        // Shipped as howdy-next.mo.
        for catalog in [
            include_str!("../po/ru.po"),
            include_str!("../po/th.po"),
            include_str!("../po/vi.po"),
        ] {
            for id in &ids {
                let (_, rest) = catalog
                    .split_once(&format!("msgid \"{id}\"\nmsgstr \""))
                    .unwrap();
                let text = rest.split('"').next().unwrap();
                assert!(!text.is_empty() && text.contains("{}") == id.contains("{}"));
            }
            // The header is the only other entry.
            assert_eq!(
                catalog
                    .lines()
                    .filter(|line| line.starts_with("msgid "))
                    .count(),
                ids.len() + 1
            );
        }
    }

    #[test]
    #[expect(unsafe_code, reason = "query the calling thread's active encoding")]
    fn environment_selects_the_message_locale_and_invalid_names_are_tolerated() {
        const EXPECTED: &str = "HOWDY_NEXT_TEST_CODESET";
        // SAFETY: nl_langinfo returns a static terminated string for the active locale.
        let codeset = || unsafe { CStr::from_ptr(libc::nl_langinfo(libc::CODESET)) }.to_owned();
        if let Ok(expected) = std::env::var(EXPECTED) {
            let before = codeset();
            let guard = MessageLocale::enter();
            assert_eq!(guard.is_some(), expected == "UTF-8");
            if guard.is_some() {
                assert_eq!(codeset().to_str(), Ok(expected.as_str()));
            }
            drop(guard);
            assert_eq!(codeset(), before);
            assert_eq!(
                translate(c"Unknown error: {}").as_c_str(),
                c"Unknown error: {}"
            );
            // SAFETY: a null directory only returns glibc's own terminated binding.
            let bound = unsafe { CStr::from_ptr(bindtextdomain(DOMAIN.as_ptr(), ptr::null())) };
            assert_eq!(bound, howdy_next_files::LOCALE_DIR);
            return;
        }
        for (locale, expected) in [("C.UTF-8", "UTF-8"), ("missing_LOCALE", "none")] {
            let status = std::process::Command::new(std::env::current_exe().unwrap())
                .args(["--exact", "abi::messages::tests::environment_selects_the_message_locale_and_invalid_names_are_tolerated"])
                .env("LC_ALL", locale)
                .env(EXPECTED, expected)
                .status()
                .unwrap();
            assert!(status.success(), "{locale}");
        }
    }

    #[test]
    #[ignore = "isolated installed root fixture with the Thai catalog and LC_ALL=th_TH.UTF-8"]
    fn installed_catalog_translates_messages() {
        assert_eq!(
            translate(c"Face verification timed out").to_str(),
            Ok("การยืนยันใบหน้าหมดเวลา")
        );
        assert_eq!(
            translate(c"Not in the catalog").as_c_str(),
            c"Not in the catalog"
        );
    }

    #[test]
    fn signal_log_includes_number_even_without_a_description() {
        assert_eq!(
            signal_message(libc::SIGTERM),
            "Child killed by signal Terminated (15)"
        );
        let realtime = libc::SIGRTMIN();
        assert_eq!(
            signal_message(realtime),
            format!("Child killed by signal {realtime}")
        );
    }

    #[derive(Default)]
    struct Conversation {
        messages: RefCell<Vec<(i32, CString)>>,
        status: i32,
    }

    #[expect(
        unsafe_code,
        reason = "record the synchronous PAM call and transfer a test reply"
    )]
    unsafe extern "C" fn record(
        count: i32,
        input: *mut *const pam::pam_message,
        reply: *mut *mut pam::pam_response,
        data: *mut c_void,
    ) -> i32 {
        if count != 1 {
            return pam::PAM_CONV_ERR;
        }
        // SAFETY: send supplies one C string and output slot. The fixture owns the
        // conversation on this thread; the caller owns both allocations on return.
        unsafe {
            let conv = &*data.cast::<Conversation>();
            let msg = **input;
            conv.messages
                .borrow_mut()
                .push((msg.msg_style, CStr::from_ptr(msg.msg).to_owned()));
            *reply = libc::calloc(1, size_of::<pam::pam_response>()).cast();
            if !(*reply).is_null() {
                (**reply).resp = libc::strdup(c"discarded".as_ptr());
            }
            conv.status
        }
    }

    #[test]
    #[expect(
        unsafe_code,
        reason = "use a private PAM transaction and query the thread locale"
    )]
    fn messages_are_advisory_and_only_a_match_authenticates() {
        let dir = tempfile::tempdir().unwrap();
        fs::write(dir.path().join("howdy-test"), "auth required pam_deny.so\n").unwrap();
        let confdir = CString::new(dir.path().as_os_str().as_encoded_bytes()).unwrap();
        let notices = Conversation::default();
        let mut conv = pam::pam_conv {
            conv: Some(record),
            appdata_ptr: (&raw const notices).cast_mut().cast(),
        };
        let mut handle = ptr::null_mut();
        // SAFETY: all inputs live until pam_end, with a writable handle slot on this thread.
        let start = unsafe {
            pam::pam_start_confdir(
                c"howdy-test".as_ptr(),
                c"test".as_ptr(),
                &raw const conv,
                confdir.as_ptr(),
                &raw mut handle,
            )
        };
        assert_eq!(start, pam::PAM_SUCCESS);
        let handle = NonNull::new(handle).unwrap();
        let pam = Pam(&handle);
        // SAFETY: null queries the caller's thread locale without changing it.
        let locale = || unsafe { libc::uselocale(ptr::null_mut()) };
        let before = locale();
        pam.notice(true);
        assert_eq!(notices.messages.take(), []);
        pam.notice(false);
        assert_eq!(
            notices.messages.take(),
            [(pam::PAM_TEXT_INFO, translate(c"Starting face verification"))]
        );
        let errors = Conversation {
            status: pam::PAM_CONV_ERR,
            ..Conversation::default()
        };
        conv.appdata_ptr = (&raw const errors).cast_mut().cast();
        // SAFETY: PAM copies the replacement conversation; both contexts outlive pam_end.
        let set =
            unsafe { pam::pam_set_item(handle.as_ptr(), pam::PAM_CONV, (&raw const conv).cast()) };
        assert_eq!(set, pam::PAM_SUCCESS);
        for silent in [false, true] {
            // The conversation fails here, which must not revoke a match.
            let matched = Outcome::Verdict(Verdict::Match);
            assert_eq!(pam.report(matched, silent, None), pam::PAM_SUCCESS);
            assert_eq!(errors.messages.take(), []);
            assert_eq!(pam.report(matched, silent, Some(c"{}")), pam::PAM_SUCCESS);
            let text = insert(translate(c"Face matched user {}"), b"{}");
            let expected = (!silent).then_some((pam::PAM_TEXT_INFO, text));
            assert_eq!(errors.messages.take(), expected.as_slice());
            for (outcome, expected) in [
                (Outcome::Verdict(Verdict::NoModel), None),
                (Outcome::Verdict(Verdict::Abort), None),
                (Outcome::Verdict(Verdict::InvalidDevice), None),
                (Outcome::Verdict(Verdict::InvalidStorage), None),
                (Outcome::Signal(libc::SIGTERM), None),
                (
                    Outcome::Verdict(Verdict::Timeout),
                    Some(translate(c"Face verification timed out")),
                ),
                (
                    Outcome::Verdict(Verdict::TooDark),
                    Some(translate(c"Camera image is too dark for detection")),
                ),
                (
                    Outcome::Unknown(99),
                    Some(insert(translate(c"Unknown error: {}"), b"99")),
                ),
            ] {
                assert_eq!(
                    pam.report(outcome, silent, Some(c"test")),
                    pam::PAM_AUTH_ERR
                );
                let expected = expected
                    .filter(|_| !silent)
                    .map(|text| (pam::PAM_ERROR_MSG, text));
                assert_eq!(errors.messages.take(), expected.as_slice());
            }
        }
        for reason in [
            Unavailable::Disabled,
            Unavailable::Ssh,
            Unavailable::ClosedLid,
            Unavailable::InvalidUser,
            Unavailable::MissingEnrollment,
            Unavailable::InvalidStorage(std::io::ErrorKind::PermissionDenied.into()),
        ] {
            assert_eq!(pam.unavailable(&reason), pam::PAM_AUTHINFO_UNAVAIL);
        }
        assert_eq!(errors.messages.take(), []);
        assert_eq!(notices.messages.take(), []);
        assert_eq!(locale(), before);
        // An SSH marker counts by presence, even when its value is empty.
        assert!(!pam.contains(c"SSH_TTY"));
        // SAFETY: Linux-PAM copies the live assignment into this transaction.
        let put = unsafe { pam::pam_putenv(handle.as_ptr(), c"SSH_TTY=".as_ptr()) };
        assert_eq!(put, pam::PAM_SUCCESS);
        assert!(pam.contains(c"SSH_TTY"));
        // SAFETY: release this live transaction once, on its calling thread.
        let end = unsafe { pam::pam_end(handle.as_ptr(), pam::PAM_AUTH_ERR) };
        assert_eq!(end, pam::PAM_SUCCESS);
    }
}
