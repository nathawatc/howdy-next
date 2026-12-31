//! Private chroot only: install the module and compare fixture for `ready` as in
//! `installed_module_follows_the_comparison`. Bind `/dev/tty`, not uinput.
//! For `match`, leave the PTY prompt unanswered. Otherwise, on each `Password: ` from the controlling PTY, send alternating `fixture-secret`
//! and `wrong-secret` lines twice. `/verify` must accept only the exact bytes
//! `fixture-secret` without a newline and never log input.

use pam_sys2 as pam;
use std::{
    cell::Cell,
    ffi::{CStr, CString, c_void},
    fs, ptr,
};

struct Host {
    calls: Cell<usize>,
    allowed: usize,
}

#[expect(
    unsafe_code,
    reason = "Linux-PAM conversation with malloc-owned responses"
)]
extern "C" fn conversation(
    count: i32,
    messages: *mut *const pam::pam_message,
    response: *mut *mut pam::pam_response,
    data: *mut c_void,
) -> i32 {
    // SAFETY: Linux-PAM supplies the callback arguments; data points to the live
    // Host owned by run(), on this thread through pam_end. Validate slots before use.
    unsafe {
        let host = &*data.cast::<Host>();
        let calls = host.calls.get();
        host.calls.set(calls.saturating_add(1));
        if response.is_null() {
            return pam::PAM_CONV_ERR;
        }
        *response = ptr::null_mut();
        if calls >= host.allowed || count != 1 || messages.is_null() {
            return pam::PAM_CONV_ERR;
        }
        let Some(message) = (*messages).as_ref() else {
            return pam::PAM_CONV_ERR;
        };
        if message.msg_style != pam::PAM_PROMPT_ECHO_OFF
            || message.msg.is_null()
            || CStr::from_ptr(message.msg) != c"Password: "
        {
            return pam::PAM_CONV_ERR;
        }
        let reply = libc::calloc(1, size_of::<pam::pam_response>()).cast::<pam::pam_response>();
        if reply.is_null() {
            return pam::PAM_BUF_ERR;
        }
        (*reply).resp = libc::strdup(c"fixture-secret".as_ptr());
        if (*reply).resp.is_null() {
            libc::free(reply.cast());
            return pam::PAM_BUF_ERR;
        }
        *response = reply;
    }
    pam::PAM_SUCCESS
}

const VERIFY: &str = "auth required pam_exec.so quiet expose_authtok /verify\n";

fn run(stack: &str, tty: bool, prompts: usize, expected: i32) {
    let dir = tempfile::tempdir().unwrap();
    fs::write(dir.path().join("howdy-prompt-test"), stack).unwrap();
    let confdir = CString::new(dir.path().as_os_str().as_encoded_bytes()).unwrap();
    let host = Host {
        calls: Cell::new(0),
        allowed: prompts,
    };
    let original = pam::pam_conv {
        conv: Some(conversation),
        appdata_ptr: (&raw const host).cast_mut().cast(),
    };
    let mut handle = ptr::null_mut();
    #[expect(
        unsafe_code,
        reason = "exercise installed modules through a private PAM stack"
    )]
    // SAFETY: strings, conversation and Host remain live through pam_end. The
    // handle and all PAM item accesses remain on this thread; copy before ending.
    unsafe {
        assert_eq!(
            pam::pam_start_confdir(
                c"howdy-prompt-test".as_ptr(),
                c"ready".as_ptr(),
                &raw const original,
                confdir.as_ptr(),
                &raw mut handle,
            ),
            pam::PAM_SUCCESS
        );
        let tty_status = if tty {
            pam::pam_set_item(handle, pam::PAM_TTY, c"/dev/tty".as_ptr().cast())
        } else {
            pam::PAM_SUCCESS
        };
        let locale = libc::uselocale(ptr::null_mut());
        let result = if tty_status == pam::PAM_SUCCESS {
            pam::pam_authenticate(handle, pam::PAM_SILENT)
        } else {
            tty_status
        };
        assert_eq!(locale, libc::uselocale(ptr::null_mut()));
        let mut item = ptr::null();
        let lookup = pam::pam_get_item(handle, pam::PAM_CONV, &raw mut item);
        let restored = if lookup == pam::PAM_SUCCESS {
            item.cast::<pam::pam_conv>().as_ref().copied()
        } else {
            None
        };
        let end = pam::pam_end(handle, result);
        assert_eq!(tty_status, pam::PAM_SUCCESS);
        assert_eq!(end, pam::PAM_SUCCESS);
        assert_eq!(result, expected, "stack:\n{stack}");
        assert_eq!(host.calls.get(), prompts, "stack:\n{stack}");
        let restored = restored.expect("PAM_CONV remains available");
        assert_eq!(restored.appdata_ptr, original.appdata_ptr);
        assert!(ptr::fn_addr_eq(
            restored.conv.expect("original callback restored"),
            original.conv.unwrap(),
        ));
    }
}

fn module(mode: &str, status: &str) -> String {
    // Only the expected status skips the denial sentinel. In particular, an
    // unexpected PAM_SUCCESS must not short-circuit the downstream verifier.
    format!(
        "auth [{status}=1 default=ignore] /pam_howdy_next.so workaround={mode}\n\
         auth requisite pam_deny.so\n"
    )
}

#[test]
#[ignore = "caller-provisioned isolated chroot, installed module/compare, verifier and externally driven controlling PTY"]
fn installed_prompt_token_flow() {
    assert_eq!(std::env::var("HOWDY_PAM_CHROOT").as_deref(), Ok("1"));
    assert!(rustix::process::geteuid().is_root());
    // The application keeps its initial C locale; only Howdy selects the environment locale.
    for path in ["/dev/uinput", "/dev/input/uinput"] {
        assert!(!std::path::Path::new(path).try_exists().unwrap());
    }
    let deferred = match std::env::var("EXPECT_COMPARE_EXIT").as_deref() {
        Ok("match") => "success",
        Ok("invalid-storage") => "auth_err",
        _ => panic!("install compare fixture and set EXPECT_COMPARE_EXIT=match|invalid-storage"),
    };

    for mode in ["native", "native-input"] {
        let first_pass = module(&format!("{mode} use_first_pass"), "auth_err");
        run(
            &(first_pass + "auth required pam_permit.so\n"),
            true,
            0,
            pam::PAM_SUCCESS,
        );
        if deferred == "success" {
            let stack = module(mode, "success") + "auth required pam_permit.so\n";
            run(&stack, true, 0, pam::PAM_SUCCESS);
            continue;
        }
        let stack = module(mode, "ignore") + VERIFY;
        run(&stack, true, 0, pam::PAM_SUCCESS);
        // Linux-PAM pam_exec maps /verify's nonzero exit to PAM_SYSTEM_ERR.
        run(&stack, true, 0, pam::PAM_SYSTEM_ERR);
    }

    for mode in ["input", "native", "native-input"] {
        // No PAM_TTY and no uinput: Howdy must defer without collecting a token.
        run(
            &(module(mode, deferred) + VERIFY),
            false,
            1,
            pam::PAM_SUCCESS,
        );
    }

    for mode in ["off", "native", "input", "native-input"] {
        // pam_exec collects PAM_AUTHTOK in module context, unlike pam_set_item
        // from the application. The verifier after Howdy must reuse that token.
        let stack = VERIFY.to_owned() + &module(mode, deferred) + VERIFY;
        run(&stack, true, 1, pam::PAM_SUCCESS);
    }
}
