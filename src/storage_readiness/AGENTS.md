# Storage Readiness Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Related: [`../storage/AGENTS.md`](../storage/AGENTS.md).

- Keep readiness and runtime descriptor open path-based through `CheckReadiness` and
  `OpenUserModelDescriptor` (INV-STO-003). Root PAM reaches these checks through
  `howdy_runtime_descriptors`.
- For legacy store operations, share `ValidateOpenedModelFd`. Readers reject empty files.
  Writers and `InspectFile` accept them so `clear` can remove damaged storage.
- Use `VerifyInheritedModelFd` to adopt an inherited model descriptor (INV-RUNTIME-FD-001).
- Phase 15 retires `LegacyUserModelLocation` and the raw-path and string overloads after callers
  pass `UserModelLocation` and `ModelUserName`.
