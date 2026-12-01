---
name: run-fuzzers
description: Configure with Clang libFuzzer and run the protocol decoder and INI editor fuzz targets.
disable-model-invocation: true
---

# Run Fuzzers

Fixed-input fuzz replay (`native-runtime-descriptor-message-fuzz-replay`,
`native-config-key-file-fuzz-replay`) runs in every CTest build. Use this procedure to build and run
the Clang libFuzzer + ASan/UBSan binaries.

## Steps

1. **Run through the entrypoint** — G6 builds the `fuzz` preset (Clang, `HOWDY_ENABLE_FUZZING=ON`,
   which fails closed if libFuzzer cannot link) and runs each fuzz target whose code changed for
   `FUZZ_SECONDS` (default 60); `SCOPE=all` runs every target:

   ```sh
   cmake -DGATES=G6 -DSCOPE=all -DFUZZ_SECONDS=300 -P cmake/verify.cmake
   ```

   Register fuzz targets with `howdy_add_module_fuzzer()`. Targets land in
   `build/fuzz/fuzzers/` and keep their corpus in `build/fuzz/corpus/<target>/`.
   `cmake/verify_tier.cmake` (`HOWDY_FUZZER_PATHS`) maps each target to the paths that select it.

2. **Run one target by hand** when reproducing a crash:

   ```sh
   cmake --preset fuzz
   cmake --build --preset fuzz --target howdy_config_key_file_fuzzer
   ./build/fuzz/fuzzers/howdy_config_key_file_fuzzer -max_total_time=30 build/fuzz/corpus/howdy_config_key_file_fuzzer
   ```

3. **Add regression inputs** — if fuzzing finds a crash or sanitizer issue, add a minimal replay
   case in the target's `*_fuzz_replay.cpp` (`src/protocol/tests/` or `src/config/tests/`) and
   verify with `ctest --preset fuzz -R fuzz-replay`.

## Done Criteria

- Each fuzz target runs for the requested duration with zero crashes or ASan/UBSan findings.
- Any discovered edge case is captured in the replay test and passes CTest.
