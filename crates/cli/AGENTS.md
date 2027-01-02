# Commands, Settings, and Installer

This guide covers `cli`, `config`, and `xtask`.

- Edit command text in [args.rs](src/args.rs) and setting text in
  [the settings list](../config/src/lib.rs). `cargo xtask dist` writes the manual pages and
  `config.toml` from them. Edit other manual text in the [templates](man).
- Keep `args.rs` free of other CLI modules, because `xtask` compiles the same file.
- Escape text from files and accounts before printing it to a terminal.
- After a change is saved, a failed message must not look like a failed change. Users would retry it.
- Test the CLI with and without the `gui` feature.
- For preview privilege or installer changes, run the installed tests from the
  [verify-changes](../../.agents/skills/verify-changes/SKILL.md) skill.
- Add each new install path to [build.rs](../files/build.rs). Cover both `install` and `uninstall`.
