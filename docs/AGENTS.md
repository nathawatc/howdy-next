# Documentation Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

- `howdy_docs` in `docs/CMakeLists.txt` combines `man/*.in` with output from the
  `howdy_docs_generator` executable. Edit option and command content in `src/config_schema`,
  `src/command_catalog`, and `src/pam_catalog`.
- Keep the [invariant registry](INVARIANTS.md) and feature map aligned with owning modules and the
  checks that enforce their contracts.
