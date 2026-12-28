---
name: invariant-code-review
description: Review local changes, branches, or PRs for correctness, security, and invariant violations. Use for pre-commit audits, re-review, or explicitly requested review-fix cycles.
---

# Review Changes Against Invariants

Review only by default. As a reviewer, inspect files, diffs, tests, guides, and history read-only.
Never edit, switch branches, or run builds, tests, formatters, or `clang-tidy`.

## Pin the Scope

- Local changes. Review `git diff HEAD` and the contents of every non-ignored untracked file from
  `git ls-files --others --exclude-standard`. Use the working tree for context.
- Branch. Resolve the requested base and head to commit IDs.
- PR. Get both IDs with `gh pr view <PR> --json baseRefOid,headRefOid`. Use those IDs instead of
  the checkout or a moving PR diff.

For a branch or PR, verify both commits and their merge base are available. Review
`git diff <base>...<head>` with the pinned IDs. Read files, callers, tests, and guides with
`git show <head>:<path>` and search with `git grep <pattern> <head> --`. Use the merge base for
removed paths and pre-change context. Pin history and blame to the same revisions. Never substitute
local files for missing objects.

## Review Each Round

1. Identify intent and map each changed path and affected boundary through root `AGENTS.md` and
   the applicable package guides at the reviewed revision. Follow declared scope beyond directory
   ancestry. Include shared test rules and the relevant workflow skills. Use `docs/INVARIANTS.md`
   for invariant definitions.
2. Apply all three [lenses and the validation rubric](references/lenses-and-rubric.md). For
   multi-file or security-critical changes, delegate the lenses in parallel to read-only agents
   when supported. Otherwise run them sequentially. Complete missing work yourself.
3. Report the verdict and stop. For a follow-up, use the independent re-review steps in the
   [review-fix protocol](references/review-fix-protocol.md). Only an explicit request for fixes
   authorizes handing blocking findings to the implementer for a fix cycle.

## Verdict

- `INCOMPLETE` if the revision, context, a lens, or validation is missing. Report gaps and confirmed
  findings. In a fix cycle, failed or unavailable implementer verification also prevents approval.
  Stop without approval for empty or generated-only scopes.
- `CHANGES REQUIRED` for a complete review with at least one blocking finding.
- `APPROVED TO COMMIT` only after full scope coverage, all three lenses, and independent validation
  with zero blocking findings. Approval does not authorize a commit.
- `ESCALATE` only for a stalled fix cycle under the protocol.
