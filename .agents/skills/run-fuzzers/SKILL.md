---
name: run-fuzzers
description: Run libFuzzer and capture protocol decoder or INI editor regressions.
disable-model-invocation: true
---

# Run Fuzzers

Follow [local CI](../run-local-ci/SKILL.md) for `ci/tools/main.py fuzz`. Require both fixed-input
replay tests and both bounded libFuzzer runs to pass without crashes or sanitizer findings.

For each finding, add a minimal regression input to the corresponding `*_fuzz_replay.cpp` in
`src/protocol/tests/` or `src/config/tests/`. Rerun the check after the fix.
