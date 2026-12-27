# PAM Package Guidelines

Parent: [`../../AGENTS.md`](../../AGENTS.md). PAM is a separate package under `src/`, not a
subsystem of the [native package](../AGENTS.md). Consult that guide for shared native boundaries.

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
- PAM-facing wrappers require a `CallerThreadToken` and verify its thread before use
  (INV-PAM-THREAD-001). The compare worker receives child state and cancellation only.
- Preserve secure response erasure, descriptor ownership, child reaping, timeout/cancellation
  semantics, and exact PAM status mapping.
- Pass owned descriptors as `ScopedFd` and child processes via spawn-time pidfds (`TrackedChild`,
  `HelperSpawn`) across internal helpers—never bare PIDs or unowned raw `int` fds outside thin
  syscall wrappers. Lock malformed helper messages, exit/reap races, and fail-closed
  `PAM_SYSTEM_ERR` mappings with table-driven negative tests.
- The `Workaround` modes and the option catalog (`workaround=` values, defaults) live in
  `src/pam_catalog`, shared with the manual generator; the module keeps parsing and
  `ShouldAskForPassword`.
- See INV-PAM-CFG-001 and INV-PAM-ISO-001 for the configured-path and link-closure contracts.
- `src/pam/CMakeLists.txt` owns the PIC `howdy_pam` library.
  `bin/pam_howdy/CMakeLists.txt` owns the module and its install rule. `src/pam/po/` owns the
  gettext catalogs (`POTFILES` and `LINGUAS`, validated by `pam-translation-catalogs`).
