# Engineering Guide

These rules apply to people and agents alike.

## Scope

Before you edit a crate, read its `//!` comments, which state its contract, and the guide that
covers it:

| Crates | Guide |
| --- | --- |
| `pam`, `helper`, `runtime` | [PAM and its helper](crates/pam/AGENTS.md) |
| `compare` | [Comparison worker](crates/compare/AGENTS.md) |
| `storage`, `enrollment`, `files` | [Files and enrollments](crates/storage/AGENTS.md) |
| `vision`, `template`, `camera` | [Camera and recognition](crates/vision/AGENTS.md) |
| `cli`, `config`, `xtask` | [Commands, settings, and installer](crates/cli/AGENTS.md) |

[deny.toml](deny.toml) lists which crates may use each sensitive one. PAM runs inside login programs
and the helper is setuid, so keep camera, recognition, storage, and command-line code out of both.
Add each new sensitive dependency to that file.

## Decisions

- Support one recognition pipeline, without plugins or alternative models.
- Compare faces without claiming to detect a photo or a screen. Password login must always work.
- Install the models with the package. Nothing downloads them at run time.
- Leave PAM services alone: only the administrator edits them.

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

Prefer dependency boundaries, then types, lints, and tests over prose. Write a rule that they cannot
express in the `//!` comment of the module that owns it. Use a guide only for a rule that spans
modules. Leave no deferred-work markers.

- [Format and lint](.agents/skills/format-code/SKILL.md) touched files.
- [Verify changes](.agents/skills/verify-changes/SKILL.md).
- [Update PAM translations](.agents/skills/update-translations/SKILL.md) for message changes.
- [Review changes](.agents/skills/invariant-code-review/SKILL.md) against the requested revision.
- [Maintain engineering guides](.agents/skills/agents-md-architect/SKILL.md) for scope or policy changes.

## Commits

Use Conventional Commits with an imperative subject of at most 72 characters. Push only on request.
