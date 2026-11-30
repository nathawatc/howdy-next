# App Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Related: [`../cli/AGENTS.md`](../cli/AGENTS.md).

## Boundaries

- `howdy_cli_core` (`howdy.cpp`, `howdy/cli.cpp`, `howdy/completion.cpp`, `howdy_entrypoint.cpp`,
  `production_dependencies.cpp`) never links cli: commands arrive as `CommandMains`
  (`src/command_catalog`), and `bin/howdy/main.cpp` passes in cli's `ProductionCommandMains()`
  (INV-APP-001, checked at configure time).
- Keep `bin/howdy/main.cpp` a thin composition of app and cli.
- Catalog data, lookup and structural validation live in `src/command_catalog`.
- `app/howdy.hpp` is the whole public surface: `HowdyDependencies`, `HowdyMainWithDependencies`,
  `ProductionHowdyDependencies`, and `RunHowdyEntrypoint`; tests inject through
  `HowdyDependencies`.

## Invariants

- Register commands through `command_catalog` and the explicit dispatcher dependency table.
- Keep top-level CLI syntax policy in app dispatch and CLI parsing rather than duplicating it inside
  subcommands.
- Preserve help and exit status behavior: help returns 0, usage errors return 2, and runtime
  failures preserve command-specific diagnostics and exit codes.
