# Review-Fix Protocol

## Implementer — Only When Fixes Are Requested

1. Start from the reviewed state. If the checkout or local edits differ, stop and clarify the
   intended edit scope. Never apply a PR fix to an unrelated checkout.
2. For each blocking `INV-<k>` cluster, apply the four [root gates](../../../../AGENTS.md#edge-cases)
   before and during repair. Record the failed contract, owning boundary, all affected callers,
   and the failure matrix. Include relevant cases such as:
   - Empty, relative, root, trailing `/.`, embedded NUL, symlink, non-regular or out-of-root paths;
     numeric and size limits.
   - Repeated calls, invalid handles, partial failure, rollback, cleanup, and post-rename
     `kDurabilityUncertain`.
   - Concurrent replacement or unlink and `EEXIST`, `ENOENT`, `ECHILD`, or `ESRCH` races.
3. Map each failure class to regression coverage across the affected entry points. For a boundary
   the code cannot control, cite the owning limitation and how the remaining contract is enforced.
4. Follow [format-code](../../format-code/SKILL.md) and [verify-changes](../../verify-changes/SKILL.md)
   for applicable checks. Report failures and missing coverage with the fix diff.

## Independent Re-Review

Return to the read-only [review workflow](../SKILL.md) for each round. Identify the new revision
or working-tree changes explicitly. Inspect the fix, tests, callers, and sibling entry points;
check each prior cluster against its contract and look for regressions or newly exposed defects.
Keep the same finding IDs for unresolved issues.

For review only, report and stop. In an authorized fix cycle:

- Stop on `INCOMPLETE` or `APPROVED TO COMMIT`. Do not claim completion if required implementer
  verification failed or could not run.
- On `CHANGES REQUIRED`, continue while fixes resolve invariants or expose new verified defects.
  There is no fixed round limit.
- If the same invariant stalls or flip-flops for two consecutive rounds without net progress,
  report `ESCALATE` with its ID, conflicting constraints, and concrete options for the user.
