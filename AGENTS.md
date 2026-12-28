# Engineering Guide

Use the [invariant registry](docs/INVARIANTS.md) to find the contract, its owner, and the checks
that enforce it. Start security-sensitive changes at the [capability index](docs/INVARIANTS.md#capabilities).

## Scope

Read the applicable guides before editing. Their scope includes sibling modules named in each guide.

- [Native code](src/AGENTS.md) covers `src/` except PAM, including the setuid helper.
- [PAM](src/pam/AGENTS.md) covers `src/pam/` and `bin/pam_howdy/`.
- [Tests](tests/AGENTS.md) applies to every suite alongside the guide for the code under test.
- Keep `bin/` and `tools/` as plain targets that compose modules through explicit links.
- For [manuals](docs/CMakeLists.txt), edit command, configuration, and PAM option text in the
  [command](src/command_catalog/), [config](src/config_schema/), or [PAM](src/pam_catalog/) catalog. Use `docs/man/*.in` for operational guidance.

## Edge Cases

1. Before editing, map boundary inputs, limits, state transitions, syscall failures, races, rollback,
   and cleanup across all sibling entry points.
2. Parse, validate, and normalize once at the owning boundary. Pass typed values and owned handles
   inward. Keep raw primitives at external interfaces and thin syscall adapters.
3. Fix the shared invariant, not one symptom. Cover the entire failure class across callers with
   table-driven negative tests. Fail closed on unexpected errors and privilege or ownership violations.
4. Enforce what the boundary controls. Do not approximate kernel semantics or shift assumptions to
   callers. Treat documented limits as settled unless the owning boundary changes.

## Changes

Prefer dependency boundaries, then types, diagnostics, and tests over prose. Use explicit dependency
and callback tables rather than registries. Explain non-obvious decisions in source. Cite the
`INV-` or `UPS-` ID for a workaround or limitation. Update the owning row, guide, or procedure
when its contract changes. Leave no deferred-work markers.

- Use `snake_case` filenames and `kebab-case` CTest names. Keep private component files together.
- Extend [link exclusions](cmake/howdy_link_closure.cmake) for new forbidden dependencies.
- Use [howdy_pkg_check_modules](cmake/howdy_pkg_config.cmake) for pkg-config dependencies.
- [Format and lint](.agents/skills/format-code/SKILL.md) touched files.
- [Verify C++ and CMake](.agents/skills/verify-changes/SKILL.md), including cross-builds and CI parity.
- [Update PAM translations](.agents/skills/update-translations/SKILL.md) for message changes.
- [Maintain CI images](.agents/skills/maintain-ci-images/SKILL.md) for workflow, CodeQL, image,
  flake, and `nix/` changes.
- [Review changes](.agents/skills/invariant-code-review/SKILL.md) against the requested revision.
- [Maintain engineering guides](.agents/skills/agents-md-architect/SKILL.md) for scope or policy changes.

## Commits

Use Conventional Commits with an imperative subject of at most 72 characters. Push only on request.
