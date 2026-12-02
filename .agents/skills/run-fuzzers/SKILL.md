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

1. **Build the fuzz targets** with the Clang `fuzz` preset:

   ```sh
   cmake --preset fuzz
   cmake --build --preset fuzz --target howdy_runtime_descriptor_message_fuzzer howdy_config_key_file_fuzzer
   ```

2. **Run the affected target** with a corpus directory and a time budget:

   ```sh
   mkdir -p build/fuzz/corpus/howdy_config_key_file_fuzzer
   ./build/fuzz/fuzzers/howdy_config_key_file_fuzzer \
     -max_total_time=60 build/fuzz/corpus/howdy_config_key_file_fuzzer
   ```

3. **Add regression inputs** — if fuzzing finds a crash or sanitizer issue, add a minimal replay
   case in the target's `*_fuzz_replay.cpp` (`src/protocol/tests/` or `src/config/tests/`) and
   verify with `ctest --preset fuzz -R fuzz-replay`.

## Done Criteria

- Each fuzz target runs for the requested duration with zero crashes or ASan/UBSan findings.
- Any discovered edge case is captured in the replay test and passes CTest.
