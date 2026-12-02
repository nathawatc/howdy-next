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

3. **Incremental clang-tidy** — run for changed C/C++ files or lint configuration. The shared
   script runs full clang-tidy when a `.clang-tidy` file changes, locally and in GitHub CI.
   Use `build/debug` because release fortification triggers false positives:

   ```sh
   cmake --build --preset debug --target howdy_version_metadata
   cmake -DBUILD_DIR=build/debug -DBASE="$(git merge-base HEAD main)" -P cmake/tidy_incremental.cmake
   ```

4. **Additional checks** — use release or ASan when the change calls for them. Follow
   `run-fuzzers` for changes to the protocol decoder or INI editor and `run-privileged-e2e`
   for changes at the installed PAM/setuid boundary.

## Done Criteria

- The full `debug` build and CTest suite and any relevant additional checks pass.
