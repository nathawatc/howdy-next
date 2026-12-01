# Compare Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Related:
[`../pam/src/runtime/AGENTS.md`](../pam/src/runtime/AGENTS.md).

## Boundaries

- `bin/howdy_compare/main.cpp` pins trust roots to UID 0 and calls `_exit` immediately after
  `RunCompareEntrypoint` flushes output and writes the verdict byte.
- [Sandbox](../compare_sandbox/AGENTS.md) owns tracing and limits.
  [Privileges](../compare_privileges/AGENTS.md) owns credential dropping and seccomp.

## Invariants

- Read config and user model strictly from inherited fds announced by
  `protocol/compare_descriptors.hpp` together with `protocol/compare_verdict.hpp`, with `user` as
  the sole positional argument; never accept `--help`/`-h` when any compare protocol environment
  variable is present.
- Call `TakeRuntimeDescriptors` before compare opens any file so announced numbers cannot alias
  compare's own fds. Abort on any missing or mismatched announcement or closed descriptor; take
  ownership of every announced fd and close each immediately after loading.
- Delegate fd type, owner, mode, and link checks to `LoadRuntimeConfigFromFd` and
  `LoadUserModelsFromFd` rather than duplicating them here.
- Preserve hardening order (INV-CMP-ORDER-001). Disable tracing before argument parsing and
  config loading. Apply limits before loading models. Recheck tracing after dropping credentials,
  then install seccomp before engine construction, warm-up, or application threads. Load
  the ONNX files and open the camera on the caller thread before seccomp blocks file opens.
- Keep engine and capture orchestration tests ONNX-free by injecting inference.
