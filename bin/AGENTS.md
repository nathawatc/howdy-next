# Entrypoint Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

- Keep entrypoints as plain targets with explicit links to the modules they compose. This
  includes build tools under `tools/`.
- `howdy` is the sole installed CLI. Install `howdy-compare` and `howdy-auth-helper` under
  `<libexecdir>/howdy`.
- See the [PAM guide](../src/pam/AGENTS.md) for the PAM module and ABI checks.
