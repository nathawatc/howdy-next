# All Test Suites

- Read the guide for the code under test. Check the suite's `CMakeLists.txt` for all translation
  units and selectors. Keep installed PAM and setuid checks in `tests/e2e`.
- Label a test that cannot run instrumented `no-sanitizer` and explain why beside the registration.
  Cover each new install path rule in [the install matrix](cmake/install_config_test.cmake).
- Declare dependencies on the test target. Use focused fixtures from `tests/include` or the
  module's own test headers. Link cross-module seams through the owner's testing target.
  Inject filesystem, clock, process, capture, renderer, and inference operations instead of relying
  on host state.
- Assert both supported outcomes when possible. Give each independently unavailable check a named
  CTest case. Reuse the executable with a selector. Only a missing runtime prerequisite warrants
  `return howdy::test::Skip(reason).exit_code` with `SKIP_RETURN_CODE 77` on that case.
- Propagate child skips only from known probes. Failed assertions, invalid fixtures, unexpected
  statuses, and cleanup failures take precedence over skips.
- For PAM, use table-driven cases for malformed helper messages, descriptor cleanup, child exit,
  signal, timeout and reap races, conversation restoration, and `PAM_SYSTEM_ERR` mappings.
- Keep fixed-input replay independent of libFuzzer availability. Check successful INI updates
  against inih through `ConfigReader`.
