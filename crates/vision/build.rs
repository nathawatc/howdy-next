//! Find the pinned models for the tests. The library itself reads only the installed ones.
//!
//! `cargo xtask dist` puts them in `target/models`. Without them, the tests that need them are
//! ignored. An explicit `HOWDY_NEXT_MODEL_DIR` must hold them, or those tests fail.

use std::{env, path::Path};

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-env-changed=HOWDY_NEXT_MODEL_DIR");
    println!("cargo:rerun-if-env-changed=CARGO_TARGET_DIR");
    println!("cargo:rustc-check-cfg=cfg(no_models)");

    // Build scripts run in the crate directory, but people type paths from the workspace root.
    let workspace = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
    let chosen = env::var_os("HOWDY_NEXT_MODEL_DIR");
    let directory = chosen.as_ref().map_or_else(
        || {
            let target = env::var_os("CARGO_TARGET_DIR").unwrap_or_else(|| "target".into());
            workspace.join(target).join("models")
        },
        |directory| workspace.join(directory),
    );
    println!(
        "cargo:rustc-env=HOWDY_NEXT_TEST_MODELS={}",
        directory.display()
    );
    if chosen.is_none() {
        println!("cargo:rerun-if-changed={}", directory.display());
        if !directory.is_dir() {
            println!("cargo:rustc-cfg=no_models");
            // Models can arrive with an old date, which Cargo would not notice. A path that never
            // exists makes it look again on every build.
            println!("cargo:rerun-if-changed=no-models");
        }
    }
}
