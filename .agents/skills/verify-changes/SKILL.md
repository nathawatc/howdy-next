---
name: verify-changes
description: Build, test, and run incremental clang-tidy locally. Use when compiling C++/CMake changes, running CTest suites, or running clang-tidy.
---

# Verify Changes Locally

Iterate with focused builds and tests, then finish with the single entrypoint,
`cmake -P cmake/verify.cmake`, which runs every gate the change's review tier requires.

## Steps

1. **Focused iteration** — configure a preset, build the affected target, and run matching CTest
   suites (check `src/<module>/tests/CMakeLists.txt` when a suite spans
   multiple TUs):

   ```sh
   cmake --preset debug
   cmake --build --preset debug --target <target> --parallel "$(nproc)"
   ctest --preset debug -R <regex>
   ```

   `cmake -DSCOPE=module:<compare|pam|...> -P cmake/verify.cmake` runs the debug
   build and suites, incremental clang-tidy, the module's fuzzers, goldens, and repository rules.

2. **Golden artifacts** — when a golden fails because of an intended change, regenerate and review
   the diff (root `AGENTS.md`, Golden Artifacts):

   ```sh
   cmake -DGATES=G7 -DUPDATE_GOLDENS=ON -P cmake/verify.cmake
   git diff -- '*golden*'
   ```

3. **Repository rules** — after editing comments, suppressions, CMake flags, `.clang-tidy`, or
   `docs/INVARIANTS.md`, run the rule and registry checks and follow each finding's `fix:` line.
   Reconfigure debug whenever module dependencies change so the checks read the current graph.
   `HOWDY-OS-HEADER` points to the owner of a direct system header. `HOWDY-API-RAW` points to the
   capability factory a public API should use:

   ```sh
   cmake --preset debug
   cmake -DGATES=G8,G9 -P cmake/verify.cmake
   ```

4. **Full verification** — before closing a change:

   ```sh
   cmake -P cmake/verify.cmake
   ```

   It prints `PASS|FAIL|SKIP <gate> <seconds>s` per gate (G1 debug, G2 release with
   `-Werror`, G3 non-unity, G4 incremental clang-tidy against `main`, G5 ASan/UBSan, G6 fuzzers
   for changed code, G7 goldens, G8 repository rules, G9 invariant registry, fault matrices, and
   state coverage, G12 test inventory),
   then `TIER=<n> RESULT=<PASS|FAIL> REPORT=build/verify/report.md`. A failing gate prints the start
   of its log; the full log is `build/verify/<gate>.log`. Paste the report into the pull request.
   A `REQUIRED G10` or `REQUIRED G11` line means the change also needs the privileged e2e suite
   (`run-privileged-e2e` skill, then `-DGATES=G10` under `run0`) or the containers
   (`-DWITH_CONTAINERS=ON`, `run-local-ci` skill).

   G4 always uses `build/debug`, never `build/release` (`_FORTIFY_SOURCE=3` triggers false
   positives; see `cmake/tidy_incremental.cmake`), and runs a full `run-clang-tidy` when a
   `.clang-tidy` or `tests/cmake/lint_config.lock` changed.

## Done Criteria

- `cmake -P cmake/verify.cmake` ends with `RESULT=PASS`, and any `REQUIRED` gate was run.
- Golden diffs in the report are intended and reviewed.
