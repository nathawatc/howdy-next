# Runtime Descriptor Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

- The helper and root PAM share `OpenRuntimeDescriptors` (INV-RUNTIME-OPEN-001).
- Open the config through `config_file` and the user model through `storage_readiness`. Return
  read-only close-on-exec descriptors and use the model status to report absent or invalid storage.
