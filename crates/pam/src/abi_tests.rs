use super::{
    pam_sm_acct_mgmt, pam_sm_authenticate, pam_sm_chauthtok, pam_sm_close_session,
    pam_sm_open_session, pam_sm_setcred,
};
use pam_sys2 as pam;
use std::ffi::{CString, c_char, c_void};
use std::{cell::Cell, fs, ptr};

#[path = "abi_prompt_tests.rs"]
mod prompt_integration;

type Hook = unsafe extern "C" fn(*mut pam::pam_handle_t, i32, i32, *mut *const c_char) -> i32;

#[test]
fn null_handle_statuses() {
    let cases: [(Hook, i32); 6] = [
        (pam_sm_authenticate, pam::PAM_SYSTEM_ERR),
        (pam_sm_setcred, pam::PAM_IGNORE),
        (pam_sm_acct_mgmt, pam::PAM_IGNORE),
        (pam_sm_open_session, pam::PAM_IGNORE),
        (pam_sm_close_session, pam::PAM_IGNORE),
        (pam_sm_chauthtok, pam::PAM_IGNORE),
    ];
    for (hook, expected) in cases {
        #[expect(unsafe_code, reason = "exercise the null-handle ABI contract")]
        // SAFETY: each hook must handle a null handle; zero argc needs no argv.
        let actual = unsafe { hook(ptr::null_mut(), 0, 0, ptr::null_mut()) };
        assert_eq!(actual, expected);
    }
}

extern "C" fn reject(
    _: i32,
    _: *mut *const pam::pam_message,
    _: *mut *mut pam::pam_response,
    data: *mut c_void,
) -> i32 {
    #[expect(unsafe_code, reason = "read this fixture's conversation status")]
    // SAFETY: the transaction supplies a live Cell on this thread through pam_end.
    unsafe {
        (*data.cast::<Cell<i32>>()).get()
    }
}

extern "C" fn count(
    _: i32,
    _: *mut *const pam::pam_message,
    _: *mut *mut pam::pam_response,
    data: *mut c_void,
) -> i32 {
    #[expect(unsafe_code, reason = "count this fixture's messages")]
    // SAFETY: the transaction supplies a live Cell on this thread through pam_end.
    let calls = unsafe { &*data.cast::<Cell<i32>>() };
    calls.set(calls.get() + 1);
    pam::PAM_CONV_ERR
}

#[test]
#[ignore = "isolated /pam_howdy_next.so and compare installation with ready enrollment; EXPECT_COMPARE_EXIT selects the fixture"]
fn installed_module_follows_the_comparison() {
    let dir = tempfile::tempdir().unwrap();
    let confdir = CString::new(dir.path().as_os_str().as_encoded_bytes()).unwrap();
    let calls = Cell::new(0);
    let conv = pam::pam_conv {
        conv: Some(count),
        appdata_ptr: (&raw const calls).cast_mut().cast(),
    };
    let fixture = std::env::var("EXPECT_COMPARE_EXIT").unwrap();
    // An SSH marker in the environment of the process or of PAM stops before the conversation.
    let ssh = matches!(fixture.as_str(), "ssh-process" | "ssh-pam");
    let required = match fixture.as_str() {
        "match" => pam::PAM_SUCCESS,
        "missing" | "invalid-config" => pam::PAM_SYSTEM_ERR,
        "invalid-storage" => pam::PAM_AUTH_ERR,
        _ if ssh => pam::PAM_AUTHINFO_UNAVAIL,
        _ => panic!("specify the installed compare fixture"),
    };
    // By default only the confirmation.
    let messages = std::env::var("EXPECT_MESSAGES").map_or(1, |count| count.parse().unwrap());
    for (callback, control, next, flags, expected) in [
        (
            None,
            "required",
            "",
            pam::PAM_SILENT,
            if ssh { required } else { pam::PAM_SYSTEM_ERR },
        ),
        (conv.conv, "required", "", pam::PAM_SILENT, required),
        (conv.conv, "required", "", 0, required),
        (
            conv.conv,
            "sufficient",
            "auth required pam_deny.so",
            pam::PAM_SILENT,
            if required == pam::PAM_SUCCESS {
                pam::PAM_SUCCESS
            } else {
                pam::PAM_AUTH_ERR
            },
        ),
        (
            conv.conv,
            "sufficient",
            "auth required pam_permit.so",
            pam::PAM_SILENT,
            pam::PAM_SUCCESS,
        ),
    ] {
        let conv = pam::pam_conv {
            conv: callback,
            ..conv
        };
        fs::write(
            dir.path().join("howdy-test"),
            format!("auth {control} /pam_howdy_next.so\n{next}\n"),
        )
        .unwrap();
        calls.set(0);
        let mut handle = ptr::null_mut();
        #[expect(
            unsafe_code,
            reason = "exercise the built cdylib via a private PAM stack"
        )]
        // SAFETY: service strings and conversation data outlive the transaction, which is
        // started, used and ended on this thread with no retained item references.
        unsafe {
            assert_eq!(
                pam::pam_start_confdir(
                    c"howdy-test".as_ptr(),
                    c"ready".as_ptr(),
                    &raw const conv,
                    confdir.as_ptr(),
                    &raw mut handle
                ),
                pam::PAM_SUCCESS
            );
            if fixture == "ssh-pam" {
                let marker = c"SSH_CONNECTION=".as_ptr();
                assert_eq!(pam::pam_putenv(handle, marker), pam::PAM_SUCCESS);
            }
            let result = pam::pam_authenticate(handle, flags);
            assert_eq!(pam::pam_end(handle, result), pam::PAM_SUCCESS);
            assert_eq!(result, expected);
        }
        if flags == pam::PAM_SILENT {
            assert_eq!(calls.get(), 0, "a silent login must show no message");
        } else if expected == pam::PAM_SUCCESS {
            assert_eq!(calls.get(), messages, "notices follow the configuration");
        }
    }
}

#[test]
fn conversation_requires_a_successful_lookup_and_callable_item() {
    let absent = pam::pam_conv {
        conv: None,
        appdata_ptr: ptr::null_mut(),
    };
    for (lookup, expected) in [
        (Err(pam::PAM_BAD_ITEM), pam::PAM_BAD_ITEM),
        (Ok(None), pam::PAM_SYSTEM_ERR),
        (Ok(Some(absent)), pam::PAM_SYSTEM_ERR),
    ] {
        assert_eq!(super::validated_conversation(lookup).unwrap_err(), expected);
    }
}

#[test]
fn configuration_errors_never_quote_the_file() {
    let error = howdy_next_config::Config::parse(b"secret_marker = 1").unwrap_err();
    assert!(error.to_string().contains("secret_marker"));
    let text = super::load_failure(&std::io::Error::other(error));
    assert!(text.contains("howdy-next test") && !text.contains("secret_marker"));
    let text = super::load_failure(&std::io::Error::other("open config.toml: denied"));
    assert!(text.contains("denied"));
}

#[test]
fn username_failures() {
    let dir = tempfile::tempdir().unwrap();
    fs::write(dir.path().join("howdy-test"), "auth required pam_deny.so\n").unwrap();
    let confdir = CString::new(dir.path().as_os_str().as_encoded_bytes()).unwrap();
    for (user, reply, expected) in [
        (ptr::null(), None, pam::PAM_SYSTEM_ERR),
        (ptr::null(), Some(pam::PAM_CONV_ERR), pam::PAM_CONV_ERR),
        (ptr::null(), Some(pam::PAM_CONV_AGAIN), pam::PAM_INCOMPLETE),
        (c"".as_ptr(), None, pam::PAM_USER_UNKNOWN),
        (c"../alice".as_ptr(), None, pam::PAM_AUTHINFO_UNAVAIL),
        (c"a\xff".as_ptr(), None, pam::PAM_AUTHINFO_UNAVAIL),
    ] {
        let callback = reply.is_some();
        let reply = Cell::new(reply.unwrap_or(pam::PAM_CONV_ERR));
        let conv = pam::pam_conv {
            conv: callback.then_some(reject),
            appdata_ptr: (&raw const reply).cast_mut().cast(),
        };
        let mut handle = ptr::null_mut();
        #[expect(unsafe_code, reason = "start a private Linux-PAM transaction")]
        // SAFETY: strings, callback data and writable handle slot are live; user may be null.
        let start = unsafe {
            pam::pam_start_confdir(
                c"howdy-test".as_ptr(),
                user,
                &raw const conv,
                confdir.as_ptr(),
                &raw mut handle,
            )
        };
        assert_eq!(start, pam::PAM_SUCCESS);
        assert!(!handle.is_null());
        #[expect(unsafe_code, reason = "exercise and release the real PAM handle")]
        // SAFETY: this thread owns the live handle, passes no arguments and ends it once.
        let (actual, retry, end) = unsafe {
            let actual = pam_sm_authenticate(handle, 0, 0, ptr::null_mut());
            let retry = if actual == pam::PAM_INCOMPLETE {
                reply.set(pam::PAM_CONV_ERR);
                Some(pam_sm_authenticate(handle, 0, 0, ptr::null_mut()))
            } else {
                None
            };
            (actual, retry, pam::pam_end(handle, retry.unwrap_or(actual)))
        };
        assert_eq!(end, pam::PAM_SUCCESS);
        assert_eq!(actual, expected);
        assert_eq!(
            retry,
            (expected == pam::PAM_INCOMPLETE).then_some(pam::PAM_CONV_ERR)
        );
    }
}
