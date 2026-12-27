# Arch Linux CI Guidelines

Parent: [`../../AGENTS.md`](../../AGENTS.md). Maintainer image build/push:
[`../README.md`](../README.md).

## Scope

Covers `ci/archlinux/` and `.github/workflows/ci.yml`.

## Invariants

- Base `Containerfile` on `docker.io/library/archlinux:latest` and keep
  `.github/workflows/ci.yml` aligned with `ghcr.io/nathawatc/howdy-next/ci-archlinux:latest`.
- Install dependencies with pacman (never build OpenCV from source in CI), clear pacman caches in
  the same layer, and keep OCI labels in `Containerfile` rather than wrapper commands.
- Keep CMake, glibc, OpenCV, yyjson, libinih, libcurl, and clang floors aligned with the project and
  `.clang-tidy`. Keep `qt6-base` for `howdy test` and the pacman locale-source override to generate
  `th_TH.UTF-8` for PAM translations and `nl_NL.UTF-8` for decimal parsing and writes.
- Keep `CCACHE_DIR`, `HOWDY_CI_HOME`, and diagnostics outside the workspace. Native (200 MB) and
  fuzz (100 MB) jobs use separate ccache namespaces keyed by architecture, matrix/target ID, and a
  runtime fingerprint of installed container package versions. Pull requests restore only;
  successful `push` runs on `main` save when the exact key missed.
- Bake root-owned fixtures into `/opt/howdy-test-models` in a separate image layer. Use
  `OfficialOpencvModels()` for all pins and verify size and SHA-256 before installation.
  Every native job must run `--verify-fixtures` offline as `nobody` before CTest and require
  real inference in JUnit (INV-MODEL-001). Rebuild stale images; never repair fixtures in CI.
- Normal native and fuzz builds/tests run as `nobody` via `setpriv` (with only `build/` and
  external scratch/cache directories owned by `nobody`, mode `0755`, never world-writable) and fail
  when the CTest preset selects no tests. Validate both reports with
  [`check_ctest.py`](../check_ctest.py) (INV-TEST-002).
- Keep privileged E2E tests excluded from GitHub Actions runners (runners lack the required
  container privileges).
