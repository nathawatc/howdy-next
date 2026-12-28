# Review Lenses and Validation Rubric

## Brief Each Delegated Reviewer

Pass the intent, exact diff scope, pinned revisions and merge base or working-tree paths, scoped
rules and guides, and assigned lens. Include the reviewer's read-only restrictions and how to read
context at the pinned revision. Require each reviewer to:

- Use tools only for specific checks. Report coverage, inaccessible evidence, and unfinished checks.
- Group candidates by broken invariant. Give exact `path:line` citations, a concrete trigger, and
  a fix at the owning boundary. Omit cosmetic suggestions.

## Lens 1. Guide and Boundary Compliance

Check every changed file against all four gates in root `AGENTS.md` under `Edge Cases` and its
scoped guides. Inspect sibling entry points, negative test coverage, target ownership, dependency
isolation, and fail-closed behavior. For tests and subprocesses, trace each conditional assertion
through child outcomes to CTest under `INV-TEST-002`. For every compliance finding, cite the exact
`AGENTS.md` path and quote the rule.

## Lens 2. Correctness and Security

Inspect the diff, surrounding functions, and callers. Report every defect with a concrete input,
state transition, or race, even if unlikely. Check for:

- Undefined behavior, dangling views or references, uninitialized state, overflow, and truncation.
- Descriptor leaks, missing `O_CLOEXEC` or `O_NOFOLLOW`, symlink and replacement races, traversal,
  path splitting errors, and ownership or mode bypasses.
- Privilege-drop ordering, seccomp, resource limits, pidfds, and child reaping errors.
- Partial rollback, leaked staged files, and mishandled uncertain commits such as
  `kDurabilityUncertain`.
- Missing defensive checks, unchecked errors, invalid transitions, misleading diagnostics, and
  missing required context.

## Lens 3. History and Regressions

Run `git log -n 10 --oneline <revision> -- <path>` and `git blame <revision> -- <path>` on affected
regions. For local changes, use `HEAD` for history and working-tree blame. New files lack prior
history. Trace prior fixes, invariants, and documented limits through sibling callers and tests.
Check for shifted assumptions, weakened fail-closed branches or regression tests, and previously
masked defects that the change exposes.

## Validate Every Candidate Independently

Check the reviewed revision and its callers yourself. Treat inaccessible evidence as a coverage
gap, not a reason to dismiss a finding.

Score these exclusions zero and drop them:

- Untouched defects outside the change's causal scope and rules from unrelated guides.
- Cosmetic comments, docs, or wording. Keep misleading errors and missing required diagnostics.
- Naming or style changes without an invariant, ownership, or concrete readability issue.
- Formatter or linter noise and justified `NOLINT` in tests or at OS or PAM ABI boundaries.
  Flag new production `NOLINT` elsewhere.
- Documented limits only if the owning boundary is unchanged. Check `INV-SSH-WONTFIX` and
  `INV-CMP-ORDER-001` where relevant. The kernel limits in `DisableCompareTracing` do not excuse
  a missing or unreadable `/proc/self/task`.

Score remaining candidates by confidence. Every verified finding blocks regardless of severity.

| Score | Evidence | Action |
| --- | --- | --- |
| 0 to 25 | False positive or misread code | Drop |
| 26 to 79 | Speculation without a proven trigger | Drop |
| 80 to 99 | Verified defect or scoped rule violation with a concrete trigger | Block |
| 100 | Code or rules prove a certain defect or contract breach | Block |

## Report by Broken Invariant

Merge symptoms of the same broken invariant across all affected sites and siblings. Report the
verdict and coverage even when the blocking count is zero.

```markdown
## Review Summary (Round <N> — <Full Review | Convergence Re-Review>)

- **Verdict:** <verdict>
- **Coverage:** <reviewed revision or working tree, completed lenses, missing evidence>
- **Blocking Invariants:** <count>

### Blocking Invariants (Must Fix Before Commit)

#### INV-1: <Broken System Invariant or Boundary> (Confidence: <80-100>)

- **Contract / Rule:** <Exact AGENTS.md quote or correctness/defensive/security invariant>
- **Affected Sites & Siblings:**
  - `path/to/file.hpp:L190-L199` — <symptom 1>
  - `path/to/file.hpp:L254-L263` — <symptom 2>
  - Sibling entry points & callers to audit together: `<FnA>`, `<FnB>`, `<FnC>`
- **Concrete Trigger / Failure Mode:** <Exact input, state transition, or race>
- **Required Invariant Fix:** <Single boundary/type repair + class-wide table-driven negative tests>
```
