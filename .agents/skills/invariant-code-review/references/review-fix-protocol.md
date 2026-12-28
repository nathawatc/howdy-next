# Review and Fix Blocking Findings

## Implementer Only, with Explicit Authorization

1. Verify that the checkout and local edits match the reviewed state. If they differ, stop and
   clarify the intended scope before editing.
2. Apply all four gates in root `AGENTS.md` under `Edge Cases` to each blocking cluster. Record
   its ID, failed contract, owner, affected callers, and failure matrix.
3. Map each failure class to regression tests across entry points. For limits outside the owner's
   control, cite the documented limitation and show how the owner enforces the remaining contract.
4. Follow [format-code](../../format-code/SKILL.md) and [verify-changes](../../verify-changes/SKILL.md) for applicable checks. Report results, failures, and
   coverage gaps with the fix diff.

## Independent Re-Review

Repeat the full read-only review for the new pinned revision or identified working-tree changes.
Inspect the fix, tests, callers, and siblings. Check each prior cluster against its contract and
retain unresolved IDs. Look for regressions and newly exposed defects.

For review only, report and stop. In an authorized fix cycle, use these stopping rules:

- Stop on `INCOMPLETE` or `APPROVED TO COMMIT`.
- On `CHANGES REQUIRED`, continue while fixes resolve invariants or expose new verified defects.
  There is no fixed round limit.
- If the same invariant stalls or reverses for two consecutive rounds without net progress,
  report `ESCALATE` with its ID, conflicting constraints, and concrete options for the user.
