//! Session policy: whether a comparison may start. This never authenticates anyone.

use crate::{Session, lid};
use howdy_next_config::{Config, Core};
use howdy_next_files::{ConfigFile, EnrollmentFile};
use howdy_next_runtime::Enrollment;
use std::{
    ffi::{CStr, OsStr},
    io,
    os::unix::ffi::OsStrExt,
};

/// Permission to attempt a comparison, never proof of authentication.
#[derive(Debug)]
#[non_exhaustive]
pub struct EligibleSession {
    pub config: Config,
    pub config_file: ConfigFile,
    pub enrollment: EnrollmentFile,
}

#[derive(Debug)]
pub enum Unavailable {
    Disabled,
    Ssh,
    ClosedLid,
    InvalidUser,
    MissingEnrollment,
    InvalidStorage(io::Error),
}

impl Session {
    /// Check session policy on the PAM caller thread before acquiring a conversation.
    /// `pam_contains` tests presence, including variables whose value is empty.
    ///
    /// # Errors
    /// Returns the reason face verification is unavailable. Lid diagnostics are
    /// independent of the result; an unknown lid state alone does not prevent a scan.
    pub fn into_eligible(
        self,
        pam_contains: impl FnMut(&CStr) -> bool,
        log: impl FnMut(&str),
    ) -> Result<EligibleSession, Unavailable> {
        self.with_environment(
            pam_contains,
            |key| std::env::var_os(OsStr::from_bytes(key.to_bytes())).is_some(),
            log,
        )
    }

    pub(super) fn with_environment(
        self,
        pam_contains: impl FnMut(&CStr) -> bool,
        process_contains: impl FnMut(&CStr) -> bool,
        log: impl FnMut(&str),
    ) -> Result<EligibleSession, Unavailable> {
        let enrollment = evaluate(
            &self.config.core,
            self.files.enrollment,
            || ssh(pam_contains, process_contains),
            || lid::closed(log),
        )?;
        Ok(EligibleSession {
            config: self.config,
            config_file: self.files.config,
            enrollment,
        })
    }
}

fn evaluate(
    policy: &Core,
    enrollment: Enrollment,
    ssh_present: impl FnOnce() -> bool,
    lid_closed: impl FnOnce() -> bool,
) -> Result<EnrollmentFile, Unavailable> {
    if policy.disabled {
        return Err(Unavailable::Disabled);
    }
    if policy.abort_if_ssh && ssh_present() {
        return Err(Unavailable::Ssh);
    }
    if policy.abort_if_lid_closed && lid_closed() {
        return Err(Unavailable::ClosedLid);
    }
    match enrollment {
        Enrollment::Ready(file) => Ok(file),
        Enrollment::InvalidUser => Err(Unavailable::InvalidUser),
        Enrollment::Missing => Err(Unavailable::MissingEnrollment),
        Enrollment::InvalidStorage(e) => Err(Unavailable::InvalidStorage(e)),
    }
}

// The caller controls these variables. `abort_if_ssh` is a convenience, and bypassing it is accepted.
fn ssh(mut pam: impl FnMut(&CStr) -> bool, mut process: impl FnMut(&CStr) -> bool) -> bool {
    [c"SSH_CONNECTION", c"SSH_CLIENT", c"SSH_TTY", c"SSHD_OPTS"]
        .into_iter()
        .any(|key| pam(key) || process(key))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_exact_ssh_markers_in_either_environment_count() {
        for key in [c"SSH_CONNECTION", c"SSH_CLIENT", c"SSH_TTY", c"SSHD_OPTS"] {
            assert!(ssh(|name| name == key, |_| false));
            assert!(ssh(|_| false, |name| name == key));
        }
        assert!(!ssh(
            |name| name == c"PAM_RHOST",
            |name| name == c"SSH_CLIENT_EXTRA"
        ));
        assert!(ssh(
            |name| {
                assert_eq!(name, c"SSH_CONNECTION");
                true
            },
            |_| panic!("process fallback")
        ));
    }

    #[test]
    fn policy_order_short_circuits_and_preserves_storage_causes() {
        let unexpected = || panic!("unexpected probe");
        let mut policy = Core {
            disabled: true,
            ..Core::default()
        };
        assert!(matches!(
            evaluate(&policy, Enrollment::Missing, unexpected, unexpected),
            Err(Unavailable::Disabled)
        ));
        policy.disabled = false;
        assert!(matches!(
            evaluate(&policy, Enrollment::InvalidUser, || true, unexpected),
            Err(Unavailable::Ssh)
        ));
        policy.abort_if_ssh = false;
        assert!(matches!(
            evaluate(&policy, Enrollment::Missing, unexpected, || true),
            Err(Unavailable::ClosedLid)
        ));
        policy.abort_if_lid_closed = false;
        assert!(matches!(
            evaluate(&policy, Enrollment::Missing, unexpected, unexpected),
            Err(Unavailable::MissingEnrollment)
        ));
        assert!(matches!(
            evaluate(&policy, Enrollment::InvalidUser, unexpected, unexpected),
            Err(Unavailable::InvalidUser)
        ));
        let invalid = Enrollment::InvalidStorage(io::Error::from_raw_os_error(libc::EACCES));
        assert!(
            matches!(evaluate(&Core::default(), invalid, || false, || false), Err(Unavailable::InvalidStorage(e)) if e.raw_os_error() == Some(libc::EACCES))
        );
    }
}
