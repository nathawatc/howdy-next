# Runtime Descriptor Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

- The helper and root PAM share `OpenRuntimeDescriptors` (INV-RUNTIME-OPEN-001).
- Open the config through `config_file` and the user model through `storage_readiness`. Return
  `VerifiedConfigFd` and `VerifiedModelFd` owners. The model status reports absent or invalid storage.
