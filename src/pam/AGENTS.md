# PAM Package Guidelines

Parent: [`../../AGENTS.md`](../../AGENTS.md).

## Subsystems

- [`src/module/AGENTS.md`](src/module/AGENTS.md): PAM ABI, eligibility, auth flow, status mapping
- [`src/prompt/AGENTS.md`](src/prompt/AGENTS.md): prompt coordinator, TTY/observed conversations,
  uinput submitter
- [`src/runtime/AGENTS.md`](src/runtime/AGENTS.md): runtime session, compare and auth-helper process
  lifecycles
- [`tests/AGENTS.md`](tests/AGENTS.md): PAM test suites, threading fakes, and installed E2E

## Package Invariants

- Fail closed on invalid dependencies, malformed or missing helper messages, rejected runtime
  descriptors, unsafe conversation restoration, unexpected process state, or config errors.
- The caller thread owns every PAM API call; worker threads never call PAM APIs.
- Preserve secure response erasure, descriptor ownership, child reaping, timeout/cancellation
  semantics, and exact PAM status mapping.
- Pass owned descriptors as `ScopedFd` and child processes via spawn-time pidfds (`TrackedChild`,
  `HelperSpawn`) across internal helpers—never bare PIDs or unowned raw `int` fds outside thin
  syscall wrappers. Lock malformed helper messages, exit/reap races, and fail-closed
  `PAM_SYSTEM_ERR` mappings with table-driven negative tests.
- The `Workaround` modes and the option catalog (`workaround=` values, defaults) live in
  `src/pam_catalog`, shared with the manual generator; the module keeps parsing and
  `ShouldAskForPassword`.
- PAM loads the config only from its configured path (INV-PAM-CFG-001): `pam_howdy`'s closure
  excludes `howdy_config_defaults` and `howdy_runtime_paths`, and `pam_explicit_config_path`
  (`HOWDY_RUNTIME_CONFIG_EXPLICIT_PATH_ONLY`) makes `config_defaults/runtime_config_defaults.hpp`
  fail to compile in any PAM target.
- `pam_howdy` must not link vision, OpenCV, `howdy_user_models`/codec, yyjson, the CLI, libcurl,
  OpenSSL, compare, or model assets: `howdy_check_forbidden_closure(pam_howdy ...)` in
  `bin/pam_howdy/CMakeLists.txt` fails configuration, and `pam-module-needed-libraries` and
  `pam-module-exports` lock `DT_NEEDED` and the six `pam_sm_*` exports as goldens.
- `src/pam/CMakeLists.txt` owns the PAM libraries and `bin/pam_howdy/CMakeLists.txt` the module and
  its install rule; `src/pam/po/` owns gettext catalogs (`POTFILES`
  and `LINGUAS`, validated by `pam-translation-catalogs`).
