---
name: maintain-ci-images
description: Maintain Arch Linux and Nix CI images, workflow trust boundaries, caches, and CodeQL coverage. Use for image rebuilds, publication, and CI or flake changes.
---

# Maintain CI Images

Use a clean, trusted checkout on the maintainer's x86_64 Linux workstation. Never run image
maintenance from a pull request. Ask before downloading models or publishing. Local verification
is not authorization to publish.

## Verify the Tooling Locally

Use rootless Podman. Rust and Cargo are only required for image maintenance. From the repository
root, run:

```sh
cargo test --locked --manifest-path ci/images/Cargo.toml
cargo build --release --locked --manifest-path ci/images/Cargo.toml
```

Run `ci/images/target/release/ci-images <build|verify|push> <arch|nix>` from the same clean
revision and login session. `build` replaces the local image set. `verify` works offline. Only
`push` needs Podman credentials for GHCR. For contributor checks with existing images, use
[verify-changes](../verify-changes/SKILL.md).

`push` moves the verified set to `$XDG_RUNTIME_DIR/howdy-ci-<target>.publishing` before contacting
GHCR. A `Published` message means success even if local cleanup warns. After an interruption or
unconfirmed push, wait for any surviving Podman push to finish and inspect the destination before
clearing the marker. Never retry just to fix cleanup. If a new push is needed, build and verify again.

## Arch Linux and Arch Linux ARM

Configure QEMU with binfmt for AArch64 construction and verification. Allow space in `TMPDIR`
for one uncompressed image at a time.

Before changing the [base pins](../../../ci/images/src/main.rs), review the exact official Arch
manifest and the [ARM publisher's build](https://github.com/lfdevs/archlinuxarm-docker), including
rootfs exclusions and keyring initialization. Check the [official ARM key](https://archlinuxarm.org/about/package-signing)
against [provisioning](../../../ci/archlinux/provision.sh). The pinned publisher initializes a local
pacman master and populates the Arch Linux ARM keyring. We require the official build key to be
trusted, not the only possible signer. Pacman enforces trusted package signatures; repository
databases may be unsigned. Stop on unknown provenance, untrusted signatures, or private signing
material in any layer. Never reset the keyring to make a build pass.

1. `build arch` builds both platforms from scratch. Never substitute a published counterpart.
2. `verify arch` audits every layer and runs pinned inference as `nobody` on each platform.
3. `push arch` publishes one OCI index to `latest`. If the result is uncertain, inspect the
   registry before retrying. Never delete a shared index by digest.

## Nix

Pin the base in [Containerfile](../../../ci/nix/Containerfile). When inputs change, bump the
publisher's `NIX_TAG` in [ci-images](../../../ci/images/src/main.rs) using `<nix-version>-<revision>`.
Use `build nix`, then `verify nix` for offline package and module checks, then `push nix`.
Update the [Nix job](../../../.github/workflows/ci.yml) to consume the new tag after publication.
Keep only dependencies and runtime tools in the image, never Howdy outputs.

## Roll Out the Migration

Before replacing Arch `latest`, run the previous AMD64 workflow's Python report check in the
candidate, not just the new `xmllint` check. Python is a transitive dependency, not guaranteed.
Keep the previous index available for rollback. Publish the verified two-platform index and the
new, separately versioned Nix image before enabling the new workflow. Confirm both Arch platforms
and the new Nix tag are available. Keep the previous Nix tag: the two dependency sets are not
interchangeable. Roll back the workflow before reverting to an AMD64-only Arch image.

## Review Workflow Changes

- Declare native coverage in the [CI matrix](../../../.github/workflows/ci.yml). Isolate compiler
  caches by architecture, compiler, preset and toolchain. PRs may restore caches but only successful
  pushes to `main` may save after an exact miss. Never cache build trees or the Nix store.
- Keep checkout credentials out of the workspace. Native builds and tests run as `nobody` with
  external caches, logs and a private home. Keep privileged E2E execution off hosted runners.
- Keep [CodeQL](../../../.github/workflows/codeql.yml) separate. Check both analyses, E2E compilation
  and job-scoped security-event permissions. Keep its Arch reference aligned with the rolling index.
