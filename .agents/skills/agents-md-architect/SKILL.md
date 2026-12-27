---
name: agents-md-architect
description: Author, audit, or refactor AGENTS.md guides. Use for hierarchy changes, stale or duplicate guidance, and engineering invariant checks.
---

# AGENTS.md Architect

## Choose Scope

- **Full audit or root policy change:** List guides from the repository root with
  `git ls-files --cached --others --exclude-standard -- ':(glob)**/AGENTS.md'`.
  Read each existing guide, including those in hidden directories.
- **Focused edit:** Read the target guide, its ancestors, affected descendants, and guides that
  link to or share the changed boundary. For a new guide, start with its parent.

Follow `Parent:` to root, checking `Child:` and `Related:` links. A package that bypasses a
physical ancestor must explain its scope. For audit-only requests, report findings without edits.

## Place Each Rule Once

1. Keep repository-wide constraints and links to workflows in [root AGENTS.md](../../../AGENTS.md).
   Check that all four [edge-case gates](../../../AGENTS.md#edge-cases) remain enforceable:
   pre-edit failure matrix, parse once, invariant fix and regression lock, and boundary ownership.
2. Put shared types and concrete failure matrices in package guides. Keep subsystem, entrypoint,
   and artifact guides specific to their boundaries, targets, and local exceptions. Link peers
   instead of copying their rules.
3. Prefer a check, type, or dependency rule over prose. For judgement calls, state the trigger,
   required action, and observable result. Keep command sequences in skills and implementation
   rationale beside the code. Use [patterns](references/patterns.md) for new guides or weak rules.

## Done Criteria

- All in-scope guides inherit without repeating or weakening parent rules. Each nested guide
  identifies its parent; links resolve and the chain reaches root without cycles.
- Verify cited paths, symbols, targets, commands, and invariant IDs against their owners. Mark
  intentionally absent files explicitly.
- Run `rumdl check` on every created or modified guide; require zero diagnostics.
