# Arch Linux CI Guidelines

Parent: [`../../AGENTS.md`](../../AGENTS.md). Maintainer image build/push:
[`../README.md`](../README.md).

## Scope

Covers `ci/archlinux/`, `ci/toolchain_packages.sh`, and the Arch jobs in `.github/workflows/ci.yml`,
`ci-native.yml`, and `ci-quality.yml`.

## Invariants

- Keep sidebar group names and shared Arch inputs in `ci.yml`. Keep the native matrix in
  `ci-native.yml` and clang-tidy and libFuzzer in `ci-quality.yml`.
- Base `Containerfile` on `docker.io/library/archlinux:latest` and keep the caller image aligned
  with `ghcr.io/nathawatc/howdy-next/ci-archlinux:latest`.
- Install dependencies with pacman (never build OpenCV from source in CI), clear pacman caches in
  the same layer, and keep OCI labels in `Containerfile` rather than wrapper commands.
- Keep CMake, glibc, OpenCV, yyjson, libinih, libcurl, and clang floors aligned with the project and
  `.clang-tidy`. Keep `qt6-base` for `howdy test` and the pacman locale-source override to generate
  `th_TH.UTF-8` for PAM translations and `nl_NL.UTF-8` for decimal parsing and writes.
- Keep `CCACHE_DIR`, `HOWDY_CI_HOME`, and diagnostics outside the workspace. Native (200 MB) and
  fuzz (100 MB) jobs key ccache by distribution, architecture, matrix/target ID, and a runtime
  fingerprint of installed container package versions. Pull requests restore only; successful `push`
  runs on `main` save when the exact key missed.
- All native matrix entries must run pinned ONNX inference. Share one manifest-keyed model cache
  across platforms and compilers. Verify hits offline with the CLI downloader before CTest
  (INV-MODEL-001).
- Normal native and fuzz builds/tests run as `nobody` via `setpriv` (with only `build/` and
  external scratch/cache directories owned by `nobody`, mode `0755`, never world-writable) and fail
  on zero discovered tests (`ctest --no-tests=error`) or unexpected skipped tests.
- Keep privileged E2E tests excluded from GitHub Actions runners (runners lack the required
  container privileges).
