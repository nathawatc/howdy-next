# Documentation Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

- `docs/CMakeLists.txt` assembles installed man pages from `man/*.in` and the
  `howdy_docs_reference` generator. Change option and command content in the inputs under
  `src/config_schema`, `src/command_catalog`, and `src/pam_catalog`.
- Keep the [invariant registry](INVARIANTS.md) and feature map aligned with owning modules and the
  checks that enforce their contracts. Validate with `native-howdy-invariant-registry`.
