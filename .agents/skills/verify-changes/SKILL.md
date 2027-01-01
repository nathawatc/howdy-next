---
name: verify-changes
description: Verify changes locally. Use for Clippy, Cargo tests, crate isolation, pinned ONNX inference, or installed PAM, helper and compare tests.
---

# Verify Changes Locally

Run from the repository root as a normal user. Stop on command failure.

Use the distribution's toolchain. Run `cargo fetch --locked` and `cargo xtask dist` once. The latter
downloads the models to `target/models`, where the tests look for them. Set `HOWDY_NEXT_MODEL_DIR`
only to use another directory. Without the models, the inference tests are ignored.

Run Clippy and the tests with default features and with `--no-default-features`:

```sh
cargo fmt --all -- --check
cargo clippy --workspace --all-targets --offline --locked -- -D warnings
cargo test --workspace --all-targets --offline --locked
```

For dependency changes, check [crate isolation](../../../deny.toml) with
`cargo deny --offline check bans`.

For PAM, helper, compare, runtime, preview privilege or installer changes, also run the
[installed tests](../../../crates/xtask/tests/installed.rs):

```sh
cargo test -p xtask --test installed --offline --locked -- --ignored
```

They use private namespaces and a temporary root, not the host's PAM. They need subordinate UID
ranges and util-linux 2.41 or newer. They do not cover cameras, uinput or authentication on a real
login service.

For changes to `packaging/nix` or install paths, run the NixOS test if Nix and `/dev/kvm` are
available. It checks the installed package in a virtual machine:

```sh
nix build --no-link --print-build-logs .#checks.x86_64-linux.module
```

For capture or recognition changes, ask before you run the
[live camera tests](references/live-camera.md).
