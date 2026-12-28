---
name: verify-changes
description: Verify C++ and CMake changes locally. Use for CTest, cross-compilation, clang-tidy, sanitizers, fuzzing, pinned ONNX inference, privileged PAM tests, or offline Nix checks.
---

# Verify Changes Locally

Run from the repository root as a normal user. Stop on command failure.

## Run the Debug Suite

For full coverage, install Git and either `mandoc` or `groff`. Use `nix develop` for a Nix shell.
Keep the host compiler for `build/debug`. For focused iteration, use `cmake --preset debug`.
Select the target and test regex from `src/<module>/tests/CMakeLists.txt` and add
`--target "$target"` to the build below and `-R "$regex"` to CTest.

Always finish with a full Debug run with warnings as errors:

```sh
cmake --preset debug -DHOWDY_WARNINGS_AS_ERRORS=ON
cmake --build --preset debug --parallel "$(nproc)"
ctest --preset debug --output-junit ctest.xml
```

CTest can exit 0 with local skips. Rerun each with `ctest --preset debug -V -R '^test-name$'`.
Report skipped names, missing prerequisites, and checks you could not run. A skip is not a pass.

For numeric config reads or writes, check `LC_ALL=nl_NL.UTF-8 locale decimal_point` prints `,`.
For PAM translations or status mapping, check `locale -a` includes `th_TH.utf8`.

## Check CI Results

For native CI parity use the [offline Arch container](references/model-inference.md#check-the-arch-linux-ci-image)
with the compiler and preset from the [native matrix](../../../.github/workflows/ci.yml). For a host
run, supply [verified fixtures](references/model-inference.md) before the full CTest run. Use
`xmllint` from libxml2 to validate the fresh report:

```sh
bash ci/test.sh check --pinned build/debug/ctest.xml
```

CI requires a nonempty suite with every case executed and passing. `--pinned` also requires the
inference marker from `native-face-model-pinned`. A focused report cannot establish full coverage.

## Select Additional Checks

Read only the references that match the change or requested check:

- C/C++ sources, headers, or `.clang-tidy`: run [incremental clang-tidy](references/clang-tidy.md).
- Cross-compilation, portability, shared headers, optimization, hardening, memory, lifetime, or
  undefined behavior: select [compiler and sanitizer builds](references/compiler-matrix.md).
- Protocol decoder, INI reader/editor, or shared fuzzing changes: [fuzzing](references/fuzzing.md).
- Vision, OpenCV, model assets, downloader, or Arch CI image and fixture changes:
  [pinned ONNX inference](references/model-inference.md).
- Installed PAM or setuid behavior: [privileged E2E](references/privileged-e2e.md) only with
  explicit user authorization.
- `flake.nix`, `flake.lock`, `nix/`, or Nix CI changes:
  [offline Nix verification](references/nix.md).

Require the full Debug build, CTest suite, and applicable checks to pass before reporting success.
