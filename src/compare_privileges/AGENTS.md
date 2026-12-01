# Compare Privileges Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Related: [`../compare_sandbox/AGENTS.md`](../compare_sandbox/AGENTS.md).

- Keep credential policy in `privileges.cpp` and `privileges/verification.cpp`; keep syscall
  adapters in `privileges/operations.cpp`. Preserve capability clearing, verification of all
  credential IDs, the regain check, and fatal fail-closed paths.
- Recheck tracing after dropping credentials, before installing seccomp (INV-CMP-ORDER-001).
- Warn and continue for `kUnsupported` and `kUnsupportedArchitecture`. Filter construction and
  installation failures abort (INV-CMP-SECCOMP-001).
- Keep the per-architecture golden and the unsupported-architecture rebuild in this module.
  Add names for new syscalls or errno values in `tests/seccomp_allowlist_dump.cpp` and regenerate
  the listing with the golden test.
