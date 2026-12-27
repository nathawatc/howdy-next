# Fuzzing

Select only the affected pair below, or both for shared fuzzing changes. Pass all selected
replays before fuzzing.

## Steps

1. **Configure Clang libFuzzer + ASan/UBSan**:

   ```sh
   CC=clang CXX=clang++ cmake --preset fuzz -DHOWDY_WARNINGS_AS_ERRORS=ON
   ```

2. **Build and replay** the affected targets:

   Protocol descriptor decoder:

   ```sh
   cmake --build --preset fuzz --parallel "$(nproc)" --target \
     howdy_runtime_descriptor_message_fuzzer howdy_runtime_descriptor_message_fuzz_replay
   ctest --preset fuzz --no-tests=error -R '^native-runtime-descriptor-message-fuzz-replay$'
   ```

   INI reader/editor:

   ```sh
   cmake --build --preset fuzz --parallel "$(nproc)" --target \
     howdy_config_key_file_fuzzer howdy_config_key_file_fuzz_replay
   ctest --preset fuzz --no-tests=error -R '^native-config-key-file-fuzz-replay$'
   ```

3. **Fuzz** once per selected pair. Set `target` to its `*_fuzzer` build target from step 2:

   ```sh
   corpus="build/fuzz/corpus/$target"
   mkdir -p "$corpus"
   ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
     timeout --foreground --kill-after=5s 75s \
     "./build/fuzz/fuzzers/$target" -max_total_time=60 "$corpus"
   ```

4. **Add regression inputs** — for a crash or sanitizer issue, add a minimal case to the target's
   `*_fuzz_replay.cpp` (`src/protocol/tests/` or `src/config/tests/`). Rebuild and replay the
   affected pair before rerunning the fuzzer.

## Done Criteria

- Each selected replay passes and its fuzzer exits 0 without timeout, crash, or sanitizer findings.
- Any discovered edge case is captured in the replay test and passes CTest.
