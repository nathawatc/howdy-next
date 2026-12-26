# CI Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

## Routing

- [Arch Linux](archlinux/AGENTS.md): x86_64 base, shared provisioning and toolchain fingerprint.
- [Arch Linux ARM](archlinuxarm/AGENTS.md): AArch64 base and package compatibility.
- [Nix](nix/AGENTS.md): `ci-nix.yml`, the Nix image, `flake.nix`, `flake.lock` and `nix/`.

## Execution

- Match image target names, directories and [caller IDs](../.github/workflows/ci.yml). Keep image
  references in caller inputs and the [native matrix](../.github/workflows/ci-native.yml) shared
  across architectures. Keep [Code Quality](../.github/workflows/ci-quality.yml) on x86_64.
- Use [main.py](tools/main.py) for local execution and image management. Read its `--help` for
  usage. Run `ci/tools/main.py test` so the bytecode prefix is set before unittest discovery.
- Keep hosted scheduling, caches and artifact handling in Actions. Both entry points run the same
  [container scripts](internal/) with warnings as errors and unchanged sanitizer coverage.
- Run native and fuzz builds and tests as `nobody` via `setpriv`. Limit writable paths to `build/`
  and external scratch, caches and diagnostics (0755, private home 0700). Reject empty suites,
  skips, disabled tests and failures. Keep privileged E2E off hosted runners.
- Require pinned ONNX inference in every native job, not just a successful fixture download.
  Verify cached models offline with the CLI downloader (INV-MODEL-001).

## Cache Ownership

- Separate diagnostics and compiler caches by distribution, architecture and build. Include the
  installed toolchain fingerprint in ccache keys (200 MB native, 100 MB fuzz). Never cache builds.
- Share one manifest-keyed model cache. Enable `save-model-cache` on exactly one caller: index zero
  is local to each matrix. Save caches only on successful `main` pushes after an exact miss.

## Images

- Keep provisioning out of workflow jobs and OCI labels in Containerfiles. Verify and publish by
  inspected image ID. Reverify after any local tag change; publishing keeps no verification state.
- Build and verify on native hardware only. Compare matching presets across architectures before
  release. Only maintainers may rebuild or explicitly publish verified images from trusted sources.
  Confirm runners can pull the published tag before deploying a workflow that uses it.
