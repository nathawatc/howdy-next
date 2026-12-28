# Review Lenses, Validation Rubric, and Output Format

Use the same [scope and reviewer boundary](../SKILL.md) for all three lenses.

## Subagent Briefing Rules

Include these constraints in each delegated review:

- Strictly read-only inspection (files, diffs, `git log`/`git blame`); never run builds, tests,
  formatters, or `clang-tidy`. Call tools only when needed for a specific check.
- Pass the exact diff scope, pinned revisions or working-tree paths, intent, and scoped guides.
  Report any inaccessible evidence or unfinished checks.
- Return candidate findings grouped by root invariant with exact `path:line` citations, concrete
  failure trigger, and boundary-level fix—never cosmetic or wording suggestions.

## The Three Specialized Lenses

### Lens 1: `AGENTS.md` & Boundary Compliance

Prompt focus:

1. Check each changed file against its scoped guides. Look for:
   - Violated **parse-once boundary** rules (raw `std::filesystem::path`, unowned raw `int` fds, or
     unvalidated strings passed across internal helpers; repeated `lexically_normal()` or
     `parent_path()` calls; implicit precondition comments like *"safe now that X ran"*).
   - Unaudited sibling entry points sharing the modified boundary.
   - For tests and subprocess harnesses, trace each conditional assertion through to CTest using
     the [INV-TEST-002 review rules](../../../../tests/AGENTS.md#rules).
   - Missing table-driven negative tests covering the full malformed input/failure class when
     security or boundary logic changed.
   - Violations of target ownership, dependency isolation, or fail-closed contracts.
2. Quote the exact `AGENTS.md` file and rule text for every compliance finding.

### Lens 2: Bug, Defensive & Security Audit

Prompt focus:

1. Inspect the diff and surrounding functions/callers for **every** genuine correctness, defensive,
   or security defect—including subtle low-probability edge cases:
   - Memory safety, lifetime, UB, integer overflow/truncation, uninitialized state, or dangling
     views/references.
   - Descriptor leaks, missing `O_CLOEXEC`/`O_NOFOLLOW`, TOCTOU/symlink/path-traversal races,
     `parent_path()` / trailing-slash / `/.` / `..` / embedded-`\0` quirks, ownership/mode bypasses.
   - Privilege-drop ordering, seccomp/rlimit/pidfd/reaping bugs, partial-failure rollback gaps,
     staged-file cleanup leaks, or mishandled `kDurabilityUncertain` / uncertain-commit states.
   - Missing defensive checks, unchecked error returns, subtle state-transition bugs, or error
     messages that actively mislead callers or omit required diagnostic context.
2. Flag every input- or state-dependent bug where you can construct a concrete failing input,
   state transition, or race sequence against the changed boundary—never skip a real bug because
   it seems unlikely.
3. Do **not** flag pre-existing untouched issues, cosmetic/wording preferences, or Settled Contracts.

### Lens 3: Git History & Regression Context

Prompt focus:

1. Use `git log -n 10 --oneline <revision> -- <path>` and `git blame <revision> -- <path>` on
   affected regions to identify prior invariants, security fixes, and documented limitations.
   For local edits use `HEAD` for history and working-tree blame; new files have no prior history.
2. Inspect sibling callers and tests of modified helpers to verify:
   - No caller's assumptions were silently broken or shifted onto another layer.
   - No prior bug fix, fail-closed branch, or regression test was weakened or bypassed.
   - No masked bug in a caller or sibling entry point was exposed by the change.
   - Documented limitations still apply to the reviewed boundary (see exclusions below).

## Validation & Confidence Scoring Rubric

Independently validate every candidate against the reviewed revision and its callers. Missing
access is a coverage gap, not evidence against a finding. Every verified defect (score >= 80)
is **Blocking**, regardless of severity:

| Score | Meaning | Action |
| --- | --- | --- |
| 0–25 | False positive, misread code, pre-existing untouched issue, cosmetic/wording churn, or Settled Contract. | Drop. |
| 26–79 | Speculative concern with no proven trigger, or stylistic/cosmetic preference with zero behavior/invariant impact. | Drop. |
| 80–99 | Verified correctness bug, subtle edge case, missing defensive check, error/rollback gap, or scoped `AGENTS.md` invariant violation with concrete trigger. | **Blocking** (cluster under root invariant). |
| 100 | Certain bug/UB/security bypass or direct contract break proven from code and rules. | **Blocking** (cluster under root invariant). |

### Mandatory Exclusions (Anti-Cosmetic Churn & Settled Contracts)

Drop immediately (score 0) when a candidate is any of the following:

- **Zero-behavior-change wording/doc churn:** Comment rewording, documentation edits, or error
  message phrasing tweaks—unless the message actively misleads callers or omits required diagnostic
  context.
- **Zero-behavior-change naming/style churn:** Renaming variables/helpers or stylistic refactors
  that do not fix an invariant, ownership boundary, or concrete readability hazard.
- **Settled contracts:** Exclude only documented limitations of unchanged owning boundaries.
  For `INV-CMP-ORDER-001`, distinguish the kernel limits documented in `DisableCompareTracing`
  from the [mandatory fail-closed task checks](../../../../src/compare_sandbox/AGENTS.md).
  An unreadable `/proc/self/task` is not an exception. See also `INV-SSH-WONTFIX`.
- **Pre-existing untouched defect:** Exists solely in unmodified code outside the diff's causal
  blast radius.
- **Formatter/linter-only noise:** Caught automatically by `clang-format`, `rumdl`, or `clang-tidy`,
  or silenced with a justified `NOLINT` in tests or at an OS or PAM ABI boundary.
  A new production `NOLINT` elsewhere is a finding.
- **Unscoped guideline:** Cited from an `AGENTS.md` belonging to an unrelated subsystem.

## Clustered Review Report Format

Merge symptoms of the same broken invariant into one finding covering all affected sites and
siblings. Use the [verdict criteria](../SKILL.md#verdict) even when the finding count is zero.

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
