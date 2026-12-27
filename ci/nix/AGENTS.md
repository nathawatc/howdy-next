# Nix CI Guidelines

Parent: [`../../AGENTS.md`](../../AGENTS.md). Maintainer image build/push:
[`../README.md`](../README.md).

## Scope

Covers `ci/nix/`, `nix/`, `flake.nix`, `flake.lock`, and `.github/workflows/ci.yml`.

## Invariants

- Base `Containerfile` on the pinned `nixos/nix` version and tag published images
  `<nix-version>-<revision>` matching `.github/workflows/ci.yml`.
- Prebuild `ci-dependencies` and `ci-runtime`, never Howdy itself; run image build and
  `nix-store --gc` in a single layer.
- Keep `check-prebuilt.sh` as the single fail-fast guard for stale or incomplete CI images.
- Run all workflow checks offline with `--no-update-lock-file`, evaluate both supported Linux
  systems (`x86_64-linux` and `aarch64-linux`), and build, test, and install-check the package on
  `x86_64-linux`. Include check inputs and pinned models in `ci-dependencies`; validate the
  package report with [`check_ctest.py`](../check_ctest.py) (INV-TEST-002).
- Keep the Nix store and native ccache separate. Do not cache build directories or publish images
  from untrusted pull requests.
