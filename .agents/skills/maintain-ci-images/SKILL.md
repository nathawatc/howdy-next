---
name: maintain-ci-images
description: Maintain Arch Linux and Nix CI images, workflow trust boundaries, caches, and CodeQL coverage. Use for image rebuilds, publication, and CI or flake changes.
---

# Maintain CI Images

Only maintainers may build or publish images. Use a trusted checkout and run from the repository
root. Get explicit permission before downloading models or pushing an image. Never publish from
an untrusted pull request.

## Preserve Workflow Isolation

Keep checkout credentials out of the workspace. Never cache build directories or mix the Nix
store with native ccache. Keep diagnostics, `CCACHE_DIR`, and `HOWDY_CI_HOME` outside the checkout.

- Run native and fuzz builds and tests as `nobody` via `setpriv`. Give that account ownership
  only of `build/` and external scratch and cache directories. Keep the home directory private.
  Never make these paths world-writable.
- Separate native and fuzz caches by architecture, matrix or target ID, and a fingerprint of
  installed package versions. Pull requests may only restore. Save only on successful pushes to
  `main` when the exact key missed.
- Apply [CI report checks](../verify-changes/SKILL.md#check-ci-results) to native and Nix runs.
  For fuzz replay, use the [combined report](../verify-changes/references/fuzzing.md).
  Keep privileged tests off GitHub Actions runners.

## Rebuild the Arch Linux Image

Keep the Arch tag in both `.github/workflows/ci.yml` and `.github/workflows/codeql.yml`.
Use `docker.io/library/archlinux:latest` and put OCI labels in the Containerfile. Use pacman,
not a source build of OpenCV. Clear its cache in the install layer. Match package floors to CMake
requirements and `.clang-tidy`. Retain `qt6-base` for the preview and the locale source override
for `th_TH.UTF-8` and `nl_NL.UTF-8`.

Rebuild the fixture layer when the [model pins](../../../src/model_assets/include/model_assets/opencv_model_manifest.hpp)
change. Keep the [installer](../../../ci/archlinux/install_test_models.sh) and model licenses in the
image build. Keep fixtures out of normal installs and production runtime paths.

```sh
image=ghcr.io/nathawatc/howdy-next/ci-archlinux:latest
podman build --pull=always --no-cache -t "$image" -f ci/archlinux/Containerfile .
```

Run the [offline Arch image check](../verify-changes/references/model-inference.md#check-the-arch-linux-ci-image).
Every native job must run `--verify-fixtures` offline as `nobody` before CTest. Rebuild a stale
image instead of repairing fixtures in CI.

## Check CodeQL Coverage

Check [both analysis jobs](../../../.github/workflows/codeql.yml) after image or target changes.
Compile the privileged E2E binaries without running them. Keep write access to security events
scoped to analysis jobs. Follow the [query policy](../../../.github/codeql/codeql-config.yml)
for intentional test fixtures.

## Rebuild the Nix Image

Pin `nixos/nix` in `ci/nix/Containerfile`. Set the workflow image tag to the base Nix version
followed by a hyphen and the image revision. Prebuild `ci-dependencies` and `ci-runtime`, never
Howdy. Include check inputs and pinned models in `ci-dependencies`. Run `nix-store --gc` in the
same layer as the prebuild.

```sh
image=$(awk '/image:.*ci-nix:/ { print $2; exit }' .github/workflows/ci.yml)
podman build --pull=always --no-cache -t "${image:?Missing Nix image}" -f ci/nix/Containerfile .
```

Run the [offline package checks](../verify-changes/references/nix.md) against the new tag.

## Publish the Verified Image

Only after the offline check passes, confirm that `image` still names the authorized tag.
Authenticate with `podman login ghcr.io` if needed.

```sh
podman push --compression-format=zstd --compression-level=20 "${image:?Select the verified image}"
```
