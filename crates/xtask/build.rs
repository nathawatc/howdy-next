//! Cargo gives `TARGET` only to build scripts. `dist` needs it to name the output directory.

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    println!(
        "cargo:rustc-env=XTASK_TARGET={}",
        std::env::var("TARGET").expect("Cargo sets TARGET")
    );
}
