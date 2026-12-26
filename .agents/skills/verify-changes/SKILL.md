---
name: verify-changes
description: Build, test, and run incremental clang-tidy locally. Use when compiling C++/CMake changes, running CTest suites, or running clang-tidy.
---

# Verify Changes Locally

## Steps

1. **Focused iteration** — configure a preset, build the affected target, and run matching
   CTest suites (check `src/<module>/tests/CMakeLists.txt` when a suite spans multiple TUs):

   ```sh
   cmake --preset debug
   cmake --build --preset debug --target <target> --parallel "$(nproc)"
   ctest --preset debug -R <regex>
   ```

2. **Full debug verification** — configure, build, and run all debug CTests:

   ```sh
   cmake --preset debug
   cmake --build --preset debug --parallel "$(nproc)"
   ctest --preset debug
   ```

3. **Incremental clang-tidy** — for changed C/C++ files or lint configuration, follow
   [local CI](../run-local-ci/SKILL.md) for `ci/tools/main.py tidy`. A `.clang-tidy` change
   triggers a full scan.

4. **Additional checks** — use release or ASan when the change calls for them. Follow
   `run-fuzzers` for changes to the protocol decoder or INI editor and `run-privileged-e2e`
   for changes at the installed PAM/setuid boundary.

## Done Criteria

- The full `debug` build and CTest suite and any relevant additional checks pass.
