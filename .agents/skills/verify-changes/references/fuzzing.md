# Replay and Fuzz Changed Inputs

Select the affected pair, or both for shared changes. Pass all selected replays before fuzzing.

1. Configure Clang libFuzzer with ASan and UBSan:

   ```sh
   CC=clang CXX=clang++ cmake --preset fuzz -DHOWDY_WARNINGS_AS_ERRORS=ON
   ```

2. Build and replay the affected targets.

   Protocol descriptor decoder:

   ```sh
   cmake --build --preset fuzz --parallel "$(nproc)" --target \
     howdy_runtime_descriptor_message_fuzzer howdy_runtime_descriptor_message_fuzz_replay
   ctest --preset fuzz -R '^native-runtime-descriptor-message-fuzz-replay$'
   ```

   INI reader/editor:

   ```sh
   cmake --build --preset fuzz --parallel "$(nproc)" --target \
     howdy_config_key_file_fuzzer howdy_config_key_file_fuzz_replay
   ctest --preset fuzz -R '^native-config-key-file-fuzz-replay$'
   ```

3. To check CI parity after building both pairs, validate the combined replay report:

   ```sh
   ctest --preset fuzz -R 'fuzz-replay$' --output-junit ctest.xml
   python3 ci/check_ctest.py build/fuzz/ctest.xml
   ```

4. Fuzz once per selected pair. Set `target` to its `*_fuzzer` build target from step 2:

   ```sh
   corpus="build/fuzz/corpus/$target"
   mkdir -p "$corpus"
   ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
     timeout --foreground --kill-after=5s 75s \
     "./build/fuzz/fuzzers/$target" -max_total_time=60 "$corpus"
   ```

5. For a crash or sanitizer issue, add a minimal case to the target's
   `*_fuzz_replay.cpp` (`src/protocol/tests/` or `src/config/tests/`). Rebuild and replay the
   affected pair before rerunning the fuzzer.

Require each replay to pass and its fuzzer to exit 0 without timeout, crash, or sanitizer findings.
