# Config File Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

- Open through `OpenSecureConfigForRead` to preserve the shared replacement retry bound
  (INV-CFG-002). The after-open hook is installed through `howdy_config_file_testing` and runs on
  the thread that opens the file.
- Use `VerifyInheritedConfigFd` to adopt an inherited config descriptor (INV-RUNTIME-FD-001).
  Content checks belong in the [config reader](../config/AGENTS.md), where blank files can be
  diagnosed and opened by the editor for repair.
- `OpenSecureConfigForRead` takes `AbsolutePath`. Use `ParseConfigFilePath` at entry points that
  receive raw paths and need config-specific syntax diagnostics.
