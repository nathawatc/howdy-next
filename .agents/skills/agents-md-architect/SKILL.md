---
name: agents-md-architect
description: Author, audit, or refactor AGENTS.md guides. Use for hierarchy changes, stale or duplicate guidance, and engineering invariant checks.
---

# Maintain AGENTS.md Guides

For an audit, report findings without edits.

## Determine Scope

- For a full audit or root policy change, run
  `git ls-files --cached --others --exclude-standard -- ':(glob)**/AGENTS.md'` at the repository root.
  Read every existing guide, including those in hidden directories.
- For a focused change, trace affected paths from root `AGENTS.md` through each applicable package
  guide. Read the target, its governing guides, affected descendants, and guides that reference the
  target or share its boundary. For a new guide, identify which guide will route readers to it.

Check scope beyond directory ancestry, including test suites, shared workflows, and Nix packaging.

## Place Each Rule Once

1. Prefer a check, type, or dependency rule. For judgement calls, specify the trigger, action,
   and observable result. Keep implementation rationale beside the code.
2. Keep invariant definitions in `docs/INVARIANTS.md`. Cite IDs where local decisions depend on them.
3. Keep global constraints and all four gates under root `Edge Cases` in force across packages.
   Link from root to skills by workflow trigger. Keep command sequences in skills.
4. Keep a local guide only when the scope changes a decision. Merge shared decisions at their
   nearest common owner. Remove inventories already available in types, build files, or tests.

## Verify the Guides

- Check that root routes each in-scope path to its rules without repeating or weakening them.
  Use downward relative links only. Check that links resolve without cycles.
- Verify paths, symbols, targets, commands, and IDs against their owners. Mark intentional absences.
- Run `rumdl check` on every new or changed guide. Resolve all diagnostics.
