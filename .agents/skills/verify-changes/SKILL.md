---
name: verify-changes
description: Verify changes locally. Use for C++/CMake builds, CTest, clang-tidy, sanitizers, fuzzing, pinned ONNX inference, privileged PAM/setuid E2E, or offline Nix package checks.
---

# Verify Changes Locally

Run from the repository root as a normal user. Stop on command failure.

## Debug Baseline

Keep the host compiler for `build/debug`. For focused iteration, use `cmake --preset debug`.
Select the target and test regex from `src/<module>/tests/CMakeLists.txt` and add
`--target "$target"` to the build below and `-R "$regex"` to CTest.

Always finish with a full Debug run with warnings as errors:

```sh
cmake --preset debug -DHOWDY_WARNINGS_AS_ERRORS=ON
cmake --build --preset debug --parallel "$(nproc)"
ctest --preset debug --output-junit ctest.xml
```

For any skipped case, rerun with `-V -R` and the exact name to see its prerequisite. To check
native CI parity, supply [verified fixtures](references/model-inference.md) before the full run,
then run `python3 ci/check_ctest.py --pinned build/debug/ctest.xml` (INV-TEST-002).

For numeric config reads or writes, check `LC_ALL=nl_NL.UTF-8 locale decimal_point` prints `,`.
For PAM translations or status mapping, check `locale -a` includes `th_TH.utf8`.

## Conditional Checks

Read only the references that match the change or requested check:

- C/C++ sources, headers, or `.clang-tidy`: run [incremental clang-tidy](references/clang-tidy.md).
- Portability, shared headers, optimization, hardening, memory, lifetime, or undefined behavior:
  select [optional compiler and sanitizer builds](references/compiler-matrix.md) as needed.
- Protocol decoder, INI reader/editor, or shared fuzzing changes: [fuzzing](references/fuzzing.md).
- Vision, OpenCV, model assets, downloader, or Arch CI image and fixture changes:
  [pinned ONNX inference](references/model-inference.md).
- Installed PAM/setuid boundary: [privileged E2E](references/privileged-e2e.md). Run the privileged
  suite only with explicit user authorization.
- `flake.nix`, `flake.lock`, `nix/`, or Nix CI changes:
  [offline Nix verification](references/nix.md).

## Done Criteria

- The full Debug build, CTest suite, and applicable checks pass. Report skipped test names,
  missing prerequisites and any checks that could not run.
