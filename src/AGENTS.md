# Native Modules

Read the guide for the affected code and its tests:

- [CLI](cli/AGENTS.md) for `app`, `command_catalog`, and `cli`.
- [Compare](compare/AGENTS.md) for `compare`, `compare_sandbox`, and `compare_privileges`.
- [Config](config/AGENTS.md) for `config_schema`, `config_file`, and `config`.
- [Storage](storage/AGENTS.md) for `storage_readiness` and `storage`.
- [Vision](vision/AGENTS.md) for `model_assets`, camera capture, and inference.

## Shared Boundaries

- Pass unnormalized paths to [file security](support/include/support/file_security.hpp). Extend the
  [shared path matrix](support/tests/file_security_test.cpp) across sibling operations, including
  symlink leaves after directory normalization and ancestors outside the validation root.
- Use support for bounded I/O and staged writes. Transfer descriptor ownership with `ScopedFd`.
  For inherited files, extend the [capability tests](config_file/tests/runtime_file_capabilities_test.cpp)
  for both descriptor kinds. Read positionally without reopening paths or moving the shared offset.
- Use the same protocol codec on both sides. For setuid helper changes, check `INV-AUTH-001`,
  `INV-PROTO-002`, `INV-PATHS-002`, and `INV-RUNTIME-OPEN-001` together. Test root PAM and the helper
  against the same file states. Send nothing on config failure. Otherwise let PAM decide eligibility
  from the config and model state. Send a model descriptor only for `kReady`.
