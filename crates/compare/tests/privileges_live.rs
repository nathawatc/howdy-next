//! Single-threaded live checks for compare's tracing, limit and non-root drop paths.

#[allow(dead_code)]
#[path = "../src/privileges.rs"]
mod privileges;

use std::{env, process::Command, sync::Arc, sync::Barrier, thread, time::Duration};

use nix::unistd::Uid;
use rustix::{
    process::{DumpableBehavior, Resource, Rlimit, dumpable_behavior, getrlimit, setrlimit},
    thread::{CapabilitySet, CapabilitySets, capabilities, no_new_privs},
};

const PROBE: &str = "HOWDY_NEXT_TEST_PRIVILEGES";
const EMPTY_CAPS: CapabilitySets = CapabilitySets {
    effective: CapabilitySet::empty(),
    permitted: CapabilitySet::empty(),
    inheritable: CapabilitySet::empty(),
};

fn main() {
    if let Ok(probe) = env::var(PROBE) {
        match probe.as_str() {
            "protect_ok" => {
                privileges::protect().unwrap();
                assert_eq!(dumpable_behavior(), Ok(DumpableBehavior::NotDumpable));
            }
            "protect_threaded" => {
                let ready = Arc::new(Barrier::new(2));
                let done = Arc::new(Barrier::new(2));
                let (r, d) = (ready.clone(), done.clone());
                let peer = thread::spawn(move || {
                    r.wait();
                    d.wait();
                });
                ready.wait();
                assert!(privileges::protect().is_err());
                done.wait();
                peer.join().unwrap();
            }
            "limits_ok" => {
                privileges::limits(Duration::from_secs(4), 4).unwrap();
                assert_eq!(no_new_privs(), Ok(true));
                for (resource, most) in [
                    (Resource::Cpu, 50),
                    (Resource::Nofile, 32),
                    (Resource::Core, 0),
                    (Resource::As, 5 << 29),
                ] {
                    let limit = getrlimit(resource);
                    assert!(
                        limit.current.is_some_and(|value| value <= most)
                            && limit.maximum.is_some_and(|value| value <= most),
                        "{resource:?}: {limit:?}"
                    );
                }
            }
            "limits_nofile_low" => {
                setrlimit(
                    Resource::Nofile,
                    Rlimit {
                        current: Some(15),
                        maximum: Some(15),
                    },
                )
                .unwrap();
                assert!(privileges::limits(Duration::from_secs(4), 4).is_err());
            }
            "drop_nonroot" => {
                if !Uid::effective().is_root() {
                    privileges::drop_privileges().unwrap();
                    assert_eq!(capabilities(None), Ok(EMPTY_CAPS));
                    assert_eq!(dumpable_behavior(), Ok(DumpableBehavior::NotDumpable));
                }
            }
            other => panic!("unknown probe: {other}"),
        }
        return;
    }

    for probe in [
        "protect_ok",
        "protect_threaded",
        "limits_ok",
        "limits_nofile_low",
        "drop_nonroot",
    ] {
        let output = Command::new(env::current_exe().unwrap())
            .env_clear()
            .env(PROBE, probe)
            .output()
            .unwrap();
        assert!(output.status.success(), "{probe}: {output:?}");
    }
}
