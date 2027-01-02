//! The only Linux-PAM module exports. PAM owns the handle and all item pointers.

#[path = "messages.rs"]
mod messages;
#[path = "prompt.rs"]
mod prompt;

use crate::{Session, Unavailable, compare::Comparison};
use pam_sys2 as pam;
use prompt::Options;
use std::{
    ffi::{CStr, CString, c_char, c_int},
    panic::catch_unwind,
    ptr::{self, NonNull},
};

// Borrowing a local NonNull makes this call-scoped, !Send and !Sync.
struct Pam<'call>(&'call NonNull<pam::pam_handle_t>);

impl Pam<'_> {
    #[expect(
        unsafe_code,
        reason = "Linux-PAM owns the current transaction and user item"
    )]
    fn username(&self) -> Result<CString, c_int> {
        // pam_get_user can call the conversation itself when PAM_USER is unset.
        if self.item(pam::PAM_USER)?.is_null() {
            self.conversation()?;
        }
        let mut name = ptr::null();
        // SAFETY: the handle is live on its calling thread; name is writable, prompt optional.
        let status = unsafe { pam::pam_get_user(self.0.as_ptr(), &raw mut name, ptr::null()) };
        match status {
            pam::PAM_CONV_AGAIN => return Err(pam::PAM_INCOMPLETE),
            pam::PAM_SUCCESS if name.is_null() => return Err(pam::PAM_USER_UNKNOWN),
            pam::PAM_SUCCESS => (),
            error => return Err(error),
        }
        // SAFETY: copy the successful, non-null PAM_USER string before the next PAM call.
        let name = unsafe { CStr::from_ptr(name) };
        if name.is_empty() {
            return Err(pam::PAM_USER_UNKNOWN);
        }
        Ok(name.to_owned())
    }

    #[expect(
        unsafe_code,
        reason = "check presence in the PAM transaction environment"
    )]
    fn contains(&self, key: &CStr) -> bool {
        // SAFETY: both inputs are live for the call. Do not retain or free the result.
        !unsafe { pam::pam_getenv(self.0.as_ptr(), key.as_ptr()) }.is_null()
    }

    #[expect(unsafe_code, reason = "read a PAM-owned transaction item")]
    fn item(&self, kind: c_int) -> Result<*const libc::c_void, c_int> {
        let mut item = ptr::null();
        // SAFETY: the handle is live and the item output slot is writable.
        let status = unsafe { pam::pam_get_item(self.0.as_ptr(), kind, &raw mut item) };
        if status == pam::PAM_SUCCESS {
            Ok(item)
        } else {
            Err(status)
        }
    }

    #[expect(unsafe_code, reason = "validate the PAM-owned conversation before use")]
    fn conversation(&self) -> Result<pam::pam_conv, c_int> {
        validated_conversation(self.item(pam::PAM_CONV).map(|item| {
            // SAFETY: on success PAM_CONV is null or points to a live pam_conv.
            unsafe { item.cast::<pam::pam_conv>().as_ref() }.copied()
        }))
    }

    #[expect(unsafe_code, reason = "log through the calling PAM transaction")]
    fn log(&self, priority: c_int, text: &str) {
        let line = CString::new(text.as_bytes().escape_ascii().to_string()).expect("escaped ASCII");
        // SAFETY: fixed format, one matching NUL-terminated argument live through the call.
        unsafe { pam::pam_syslog(self.0.as_ptr(), priority, c"%s".as_ptr(), line.as_ptr()) };
    }

    fn authenticate(&self, silent: bool, options: Options) -> c_int {
        let name = match self.username() {
            Ok(name) => name,
            Err(status) => {
                if status != pam::PAM_INCOMPLETE {
                    self.log(libc::LOG_ERR, "Unable to determine the user");
                }
                return status;
            }
        };
        // Check before opening anything, so that root and other hosts give the same answer.
        let Some(user) = name.to_str().ok().and_then(|name| name.parse().ok()) else {
            return self.unavailable(&Unavailable::InvalidUser);
        };
        let session = match Session::load(&user, |text| self.log(libc::LOG_WARNING, text)) {
            Ok(session) => session,
            Err(error) => {
                self.log(libc::LOG_ERR, &load_failure(&error));
                return pam::PAM_SYSTEM_ERR;
            }
        };
        match session.into_eligible(
            |key| self.contains(key),
            |text| self.log(libc::LOG_ERR, text),
        ) {
            Err(reason) => self.unavailable(&reason),
            Ok(eligible) => {
                if let Err(status) = self.conversation() {
                    self.log(libc::LOG_ERR, "PAM conversation is unavailable");
                    return status;
                }
                if eligible.config.core.detection_notice {
                    self.notice(silent);
                }
                let comparison = match Comparison::launch(&eligible) {
                    Ok(worker) => worker,
                    Err(error) => {
                        self.log(libc::LOG_ERR, &format!("Cannot launch compare: {error}"));
                        return pam::PAM_SYSTEM_ERR;
                    }
                };
                let confirm = !eligible.config.core.no_confirmation;
                self.coordinate(comparison, options, silent, confirm.then_some(&name))
            }
        }
    }

    /// Defer to the next service without contacting the user.
    fn unavailable(&self, reason: &Unavailable) -> c_int {
        match reason {
            Unavailable::Disabled => self.log(libc::LOG_INFO, "Face verification disabled"),
            Unavailable::Ssh => {
                self.log(libc::LOG_INFO, "Face verification skipped for SSH session");
            }
            Unavailable::ClosedLid => {
                self.log(libc::LOG_INFO, "Face verification skipped: lid is closed");
            }
            Unavailable::InvalidUser => {
                self.log(libc::LOG_WARNING, "Invalid username for face verification");
            }
            Unavailable::MissingEnrollment => {
                self.log(libc::LOG_WARNING, "No enrolled face model");
            }
            Unavailable::InvalidStorage(e) => {
                self.log(libc::LOG_ERR, &format!("Invalid enrollment storage: {e}"));
            }
        }
        pam::PAM_AUTHINFO_UNAVAIL
    }
}

fn load_failure(error: &std::io::Error) -> String {
    // TOML diagnostics can contain the configuration's source text.
    if let Some(cause) = error.get_ref()
        && cause.is::<howdy_next_config::Error>()
    {
        "Invalid config.toml; run howdy-next test".to_owned()
    } else {
        format!("Runtime file access failed: {error}")
    }
}

fn validated_conversation(
    item: Result<Option<pam::pam_conv>, c_int>,
) -> Result<pam::pam_conv, c_int> {
    item?
        .filter(|conv| conv.conv.is_some())
        .ok_or(pam::PAM_SYSTEM_ERR)
}

#[expect(unsafe_code, reason = "Linux-PAM calls this symbol by name")]
// SAFETY: only this cdylib defines this hook; signature matches security/pam_modules.h.
#[unsafe(no_mangle)]
unsafe extern "C" fn pam_sm_authenticate(
    handle: *mut pam::pam_handle_t,
    flags: c_int,
    count: c_int,
    argv: *mut *const c_char,
) -> c_int {
    let Some(handle) = NonNull::new(handle) else {
        return pam::PAM_SYSTEM_ERR;
    };
    catch_unwind(|| {
        // SAFETY: Linux-PAM provides count argument slots and live, terminated strings.
        let options = unsafe { Options::parse(count, argv) };
        Pam(&handle).authenticate(flags & pam::PAM_SILENT != 0, options)
    })
    .unwrap_or(pam::PAM_SYSTEM_ERR)
}

macro_rules! unsupported {
    ($($name:ident),+ $(,)?) => {$(
        #[expect(unsafe_code, reason = "required Linux-PAM hook")]
        // SAFETY: unique module export with the Linux-PAM signature. No pointers are accessed.
        #[unsafe(no_mangle)]
        const extern "C" fn $name(_: *mut pam::pam_handle_t, _: c_int, _: c_int, _: *mut *const c_char) -> c_int {
            pam::PAM_IGNORE
        }
    )+};
}

unsupported!(
    pam_sm_setcred,
    pam_sm_acct_mgmt,
    pam_sm_open_session,
    pam_sm_close_session,
    pam_sm_chauthtok
);

#[cfg(test)]
#[path = "abi_tests.rs"]
mod tests;
