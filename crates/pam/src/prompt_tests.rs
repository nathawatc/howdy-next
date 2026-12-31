use super::*;
use std::{
    ffi::{CString, c_void},
    fs,
    ptr::{self, NonNull},
    sync::mpsc,
};

#[test]
fn first_workaround_wins_and_unknown_values_disable_it() {
    for (value, expected) in [
        (c"workaround=native", Workaround::Native),
        (c"workaround=input", Workaround::Input),
        (c"workaround=native-input", Workaround::NativeInput),
        (c"workaround=", Workaround::Off),
        (c"workaround=Native", Workaround::Off),
        (c"workaround=\xff", Workaround::Off),
    ] {
        let mut args = [
            ptr::null(),
            c"other".as_ptr(),
            value.as_ptr(),
            c"workaround=input".as_ptr(),
            c"use_first_pass".as_ptr(),
        ];
        #[expect(unsafe_code, reason = "exercise counted PAM argument lists")]
        // SAFETY: all five slots and non-null strings remain live for parsing.
        unsafe {
            for count in [4, 5] {
                assert_eq!(
                    Options::parse(count, args.as_mut_ptr()),
                    Options {
                        mode: expected,
                        use_first_pass: count == 5
                    }
                );
            }
            for count in [-1, 0, 2] {
                assert_eq!(
                    Options::parse(count, args.as_mut_ptr()).mode,
                    Workaround::Off
                );
            }
            assert_eq!(Options::parse(1, ptr::null_mut()).mode, Workaround::Off);
            let mut valued = [c"use_first_pass=yes".as_ptr(), c"use_first_passed".as_ptr()];
            assert!(Options::parse(1, valued.as_mut_ptr()).use_first_pass);
            assert!(!Options::parse(1, valued.as_mut_ptr().add(1)).use_first_pass);
        }
    }
}

#[test]
fn the_manual_documents_every_option() {
    let page = include_str!("../../cli/man/pam_howdy_next.8.in").replace("\\-", "-");
    for option in [
        "workaround=native",
        "workaround=input",
        "workaround=native-input",
        "use_first_pass",
    ] {
        assert!(
            page.contains(&format!(".TP\n\\fB{option}\\fR\n")),
            "{option}"
        );
    }
    // The examples must not suggest accepting blank passwords.
    assert!(
        !page
            .lines()
            .any(|line| line.starts_with("auth ") && line.contains("nullok"))
    );
}

#[test]
fn only_native_input_falls_back_on_unavailable_terminal_lock() {
    for error in [
        io::ErrorKind::Unsupported,
        io::ErrorKind::PermissionDenied,
        io::ErrorKind::WouldBlock,
    ] {
        assert!(!Workaround::Native.fallback_to_input(error));
        assert_eq!(
            Workaround::NativeInput.fallback_to_input(error),
            error != io::ErrorKind::WouldBlock
        );
    }
}

#[test]
fn password_collection_only_defers_to_the_next_module() {
    let matched = Outcome::Verdict(Verdict::Match);
    for outcome in [
        Outcome::Verdict(Verdict::NoModel),
        Outcome::Verdict(Verdict::Timeout),
        Outcome::Signal(9),
        matched,
    ] {
        for first in [false, true] {
            for status in [pam::PAM_SYSTEM_ERR, pam::PAM_INCOMPLETE] {
                assert_eq!(decide(first, status, outcome), Decision::Password(status));
            }
            assert_eq!(
                decide(first, pam::PAM_SUCCESS, outcome),
                if !first && outcome == matched {
                    Decision::Compare(matched)
                } else {
                    Decision::Password(pam::PAM_IGNORE)
                }
            );
            assert_eq!(
                decide(first, pam::PAM_AUTHTOK_ERR, outcome),
                if first {
                    Decision::Password(pam::PAM_AUTHTOK_ERR)
                } else {
                    Decision::Compare(outcome)
                }
            );
        }
    }
}

#[test]
fn only_a_failed_terminal_restore_overrides_a_match() {
    let matched = Outcome::Verdict(Verdict::Match);
    assert_eq!(
        decide(false, terminal_failure(pam::PAM_SYSTEM_ERR), matched),
        Decision::Password(pam::PAM_SYSTEM_ERR)
    );
    assert_eq!(
        decide(false, terminal_failure(pam::PAM_CONV_ERR), matched),
        Decision::Compare(matched)
    );
}

#[test]
fn a_match_presses_enter_once_on_the_virtual_keyboard() {
    use std::io::Read as _;
    for (script, verdict, events) in [
        (c"exit 0", Verdict::Match, 4),
        (c"exit 13", Verdict::TooDark, 0),
    ] {
        let (keyboard, writer) = std::os::unix::net::UnixStream::pair().unwrap();
        keyboard
            .set_read_timeout(Some(Duration::from_secs(2)))
            .unwrap();
        let (job, _) = crate::compare::test_launch(script);
        let decision = race(
            job,
            Some(Submitter::from_fd(writer.into())),
            &mut Vec::new(),
            |progress| {
                progress.active(true);
                if events == 0 {
                    drop(
                        progress
                            .changed
                            .wait_while(progress.state.lock().unwrap(), |s| !s.compared)
                            .unwrap(),
                    );
                } else {
                    // Return only after the press, like an application that reads Enter.
                    (&keyboard).read_exact(&mut [0; 1]).unwrap();
                }
                Err(pam::PAM_AUTHTOK_ERR)
            },
        );
        assert_eq!(decision, Ok(Decision::Compare(Outcome::Verdict(verdict))));
        let mut rest = Vec::new();
        (&keyboard).read_to_end(&mut rest).unwrap();
        let sent = rest.len() + usize::from(events > 0);
        assert_eq!(sent, events * size_of::<libc::input_event>());
    }
}

#[test]
fn only_an_authorized_comparison_before_return_can_interrupt() {
    for matched in [false, true] {
        let run = Progress::default();
        run.active(true);
        assert!(run.returned());
        run.compared(matched, Some(|| panic!("late submission")))
            .unwrap();
        let run = Progress::default();
        run.compared(matched, None::<fn() -> io::Result<()>>)
            .unwrap();
        assert_eq!(run.cancel_native.load(Ordering::Acquire), matched);
        assert!(!run.returned());
    }
    let run = Progress::default();
    run.active(true);
    run.compared(false, Some(|| panic!("failure submitted")))
        .unwrap();
}

#[test]
#[expect(
    unsafe_code,
    reason = "private Linux-PAM handle and synthetic application callback"
)]
fn deferred_input_retries_on_the_same_handle_with_a_fresh_submission() {
    extern "C" fn host(
        count: i32,
        messages: *mut *const pam::pam_message,
        _: *mut *mut pam::pam_response,
        data: *mut c_void,
    ) -> i32 {
        // SAFETY: the fixture owns the receiver through both single-message callbacks.
        let rx = unsafe { &*data.cast::<mpsc::Receiver<i32>>() };
        // SAFETY: send supplies one live PAM message on this thread.
        if count != 1 || unsafe { (**messages).msg_style } != pam::PAM_PROMPT_ECHO_OFF {
            return pam::PAM_SYSTEM_ERR;
        }
        rx.recv_timeout(Duration::from_secs(2))
            .unwrap_or(pam::PAM_SYSTEM_ERR)
    }

    let (tx, rx) = mpsc::channel::<i32>();
    let conv = pam::pam_conv {
        conv: Some(host),
        appdata_ptr: (&raw const rx).cast_mut().cast(),
    };
    let dir = tempfile::tempdir().unwrap();
    fs::write(dir.path().join("howdy-test"), "auth required pam_deny.so\n").unwrap();
    let confdir = CString::new(dir.path().as_os_str().as_encoded_bytes()).unwrap();
    let mut handle = ptr::null_mut();
    // SAFETY: handle output is writable, and all inputs live until pam_end.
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
    for (reply, expected) in [
        (pam::PAM_CONV_AGAIN, pam::PAM_INCOMPLETE),
        (pam::PAM_CONV_ERR, pam::PAM_AUTHTOK_ERR),
    ] {
        let progress = Progress::default();
        thread::scope(|scope| {
            let task = scope.spawn(|| {
                progress.compared(
                    true,
                    Some(|| {
                        assert!(progress.state.lock().unwrap().active);
                        tx.send(reply).unwrap();
                        Ok(())
                    }),
                )
            });
            let result = pam.collect_password(None, &progress);
            // A match from now on must not press Enter in whatever has the focus.
            assert!(!progress.state.lock().unwrap().active);
            assert!(!progress.returned());
            task.join().unwrap().unwrap();
            assert_eq!(result, Err(expected));
        });
        assert_eq!(pam.conversation().unwrap().appdata_ptr, conv.appdata_ptr);
        assert!(rx.try_recv().is_err());
    }
    // SAFETY: this test owns the live handle and ends it once.
    let end = unsafe { pam::pam_end(handle.as_ptr(), pam::PAM_AUTH_ERR) };
    assert_eq!(end, pam::PAM_SUCCESS);
}

#[test]
fn a_match_waiting_for_a_prompt_never_submits_after_the_return() {
    let progress = Progress::default();
    thread::scope(|scope| {
        let worker = scope.spawn(|| progress.compared(true, Some(|| panic!("stray Enter"))));
        // Seeing the flag under the lock proves that the worker now waits for a prompt.
        while !progress.state.lock().unwrap().compared {
            thread::yield_now();
        }
        assert!(!progress.returned());
        worker.join().unwrap().unwrap();
    });
}

#[test]
fn input_failure_never_retries_or_aborts_native() {
    for failure in [io::ErrorKind::BrokenPipe, io::ErrorKind::TimedOut] {
        let progress = Progress::default();
        progress.active(true);
        let error = progress
            .compared(
                true,
                Some(|| {
                    if failure == io::ErrorKind::BrokenPipe {
                        return Err(failure.into());
                    }
                    Ok(())
                }),
            )
            .unwrap_err();
        assert_eq!(error.kind(), failure);
        assert!(!progress.cancel_native.load(Ordering::Acquire));
        assert!(!progress.returned());
    }
}

#[derive(Clone, Copy)]
enum TestConvMode {
    PasswordOkWithGarbageRetcode,
    NullReply,
    NullResp,
}

#[expect(
    unsafe_code,
    reason = "synthetic PAM conversation callback for race and reply edge cases"
)]
extern "C" fn test_conv_cb(
    count: i32,
    _: *mut *const pam::pam_message,
    reply: *mut *mut pam::pam_response,
    data: *mut c_void,
) -> i32 {
    if count != 1 {
        return pam::PAM_SYSTEM_ERR;
    }
    // SAFETY: fixture keeps Cell<TestConvMode> live across the synchronous callback.
    let mode = unsafe { (&*data.cast::<std::cell::Cell<TestConvMode>>()).get() };
    match mode {
        TestConvMode::PasswordOkWithGarbageRetcode => {
            // SAFETY: caller owns the returned malloc'd pam_response and strdup'd resp.
            unsafe {
                let slot = libc::malloc(size_of::<pam::pam_response>()).cast::<pam::pam_response>();
                (*slot).resp = libc::strdup(c"secret".as_ptr());
                (*slot).resp_retcode = 0x1234;
                *reply = slot;
            }
        }
        TestConvMode::NullReply => {
            // SAFETY: writable reply pointer; leave null on PAM_SUCCESS.
            unsafe { *reply = ptr::null_mut() };
        }
        TestConvMode::NullResp => {
            // SAFETY: caller owns the returned calloc'd response with null resp.
            unsafe {
                *reply = libc::calloc(1, size_of::<pam::pam_response>()).cast();
            }
        }
    }
    pam::PAM_SUCCESS
}

#[test]
#[expect(
    unsafe_code,
    reason = "private Linux-PAM handle and test conversation callbacks"
)]
fn race_and_password_reply_edge_cases_preserve_invariants() {
    use rustix::process::{WaitId, WaitIdOptions, waitid};
    use std::{cell::Cell, os::fd::AsFd};

    let dir = tempfile::tempdir().unwrap();
    fs::write(dir.path().join("howdy-test"), "auth required pam_deny.so\n").unwrap();
    let confdir = CString::new(dir.path().as_os_str().as_encoded_bytes()).unwrap();
    let mode = Cell::new(TestConvMode::PasswordOkWithGarbageRetcode);
    let conv = pam::pam_conv {
        conv: Some(test_conv_cb),
        appdata_ptr: (&raw const mode).cast_mut().cast(),
    };
    let mut handle = ptr::null_mut();
    // SAFETY: all inputs live until pam_end.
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

    let assert_reaped = |pidfd: &std::os::fd::OwnedFd| {
        assert_eq!(
            waitid(
                WaitId::PidFd(pidfd.as_fd()),
                WaitIdOptions::EXITED | WaitIdOptions::NOHANG
            )
            .unwrap_err(),
            rustix::io::Errno::CHILD
        );
    };

    // 1. Password-first with non-zero resp_retcode is NOT rejected as PAM_AUTHTOK_ERR
    // (Linux-PAM denies pam_set_item(PAM_AUTHTOK) outside a module call with PAM_SYSTEM_ERR,
    // proving resp_retcode was ignored and set_token was reached) and cancels/reaps the live child.
    let (job, pidfd) = crate::compare::test_launch(c"exec /bin/sleep 30");
    let mut diagnostics = Vec::new();
    let started = std::time::Instant::now();
    let decision = race(job, None, &mut diagnostics, |progress| {
        pam.collect_password(None, progress)
    })
    .unwrap();
    assert_eq!(decision, Decision::Password(pam::PAM_SYSTEM_ERR));
    // A typed password ends the scan instead of waiting for its deadline.
    assert!(started.elapsed() < Duration::from_secs(2));
    assert_reaped(&pidfd);

    // 1b. A cancelled prompt ends the scan and returns its own error.
    let (job, pidfd) = crate::compare::test_launch(c"exec /bin/sleep 30");
    assert_eq!(
        race(job, None, &mut diagnostics, |_| Err(pam::PAM_AUTHTOK_ERR)),
        Ok(Decision::Password(pam::PAM_AUTHTOK_ERR))
    );
    assert_reaped(&pidfd);

    // 2. Malformed PAM_SUCCESS replies (null reply / null resp) fail closed with PAM_AUTHTOK_ERR.
    for bad in [TestConvMode::NullReply, TestConvMode::NullResp] {
        mode.set(bad);
        assert_eq!(
            pam.collect_password(None, &Progress::default()),
            Err(pam::PAM_AUTHTOK_ERR)
        );
    }

    // 3. Compare-first failure + subsequent password error returns Decision::Compare(outcome).
    let (job, _) = crate::compare::test_launch(c"exit 13");
    let mut diagnostics = Vec::new();
    assert_eq!(
        race(job, None, &mut diagnostics, |progress| {
            let _guard = progress
                .changed
                .wait_while(progress.state.lock().unwrap(), |s| !s.compared)
                .unwrap();
            Err(pam::PAM_AUTHTOK_ERR)
        })
        .unwrap(),
        Decision::Compare(Outcome::Verdict(Verdict::TooDark))
    );

    // 3b. A match interrupts the prompt and wins over its error.
    let (job, _) = crate::compare::test_launch(c"exit 0");
    let mut diagnostics = Vec::new();
    assert_eq!(
        race(job, None, &mut diagnostics, |progress| {
            while !progress.cancel_native.load(Ordering::Acquire) {
                thread::yield_now();
            }
            Err(pam::PAM_AUTHTOK_ERR)
        })
        .unwrap(),
        Decision::Compare(Outcome::Verdict(Verdict::Match))
    );

    // 4. Panic during password collection cancels/reaps live child and returns PAM_SYSTEM_ERR.
    let (job, pidfd) = crate::compare::test_launch(c"exec /bin/sleep 30");
    let mut diagnostics = Vec::new();
    assert_eq!(
        race(job, None, &mut diagnostics, |_| {
            panic!("simulated panic in password collection")
        }),
        Err(pam::PAM_SYSTEM_ERR)
    );
    assert_reaped(&pidfd);

    // SAFETY: release handle once on caller thread.
    let end = unsafe { pam::pam_end(handle.as_ptr(), pam::PAM_SUCCESS) };
    assert_eq!(end, pam::PAM_SUCCESS);
}
