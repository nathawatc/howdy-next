---
name: invariant-code-review
description: Review local changes, branches, or PRs for correctness, security, and invariant violations. Use for pre-commit audits, re-review, or explicitly requested review-fix cycles.
---

# Invariant Code Review

**Review only by default.** Inspect diffs, files, tests, guidance, and history read-only. Never edit,
switch branches, or run builds, tests, formatters, or `clang-tidy` as the reviewer.

## Pin the Review Scope

- **Local:** Review `git diff HEAD` plus the contents of non-ignored untracked files from
  `git ls-files --others --exclude-standard`. Use the working tree for context.
- **Branch:** Resolve the requested base and head to commit IDs. Review `git diff <base>...<head>`.
- **PR:** Get `baseRefOid` and `headRefOid` with `gh pr view <PR> --json baseRefOid,headRefOid`.
  Use those IDs for the branch comparison, not the current checkout or a moving PR diff.

For committed scopes, verify both commits and their merge base are available. Read files, callers,
tests, and guides with `git show <head>:<path>` and search with `git grep <pattern> <head> --`.
Use the merge base for deleted paths and pre-change context. Pin history and blame to the same
revisions. Never substitute local files for unavailable objects.

## Review

1. Identify the changed paths and intent. Follow each nearest `AGENTS.md` through its `Parent:`
   links to root and consult `Related:` guides for affected boundaries. Check the root map for
   guides that cover paths outside their directories, including shared workflows. Apply each
   guide's declared scope at the reviewed revision.
2. Use the [review lenses and rubric](references/lenses-and-rubric.md). For multi-file or
   security-critical changes, run the three lenses in parallel with read-only agents when
   supported. Otherwise run all three sequentially. Complete any missing lens yourself.
3. Report the verdict and stop. Only when the user explicitly requests fixes, hand blocking
   findings to the implementer and follow the [review-fix protocol](references/review-fix-protocol.md).
   Use that protocol's re-review steps for follow-up reviews without assuming permission to edit.

## Verdict

- **`INCOMPLETE`** — the revision, required context, a lens, or validation is missing. Report the
  gap and any confirmed findings. In a fix cycle this includes failed or unavailable implementer
  verification. Stop without approval for an empty or generated-only scope.
- **`CHANGES REQUIRED`** — review complete with one or more blocking findings.
- **`APPROVED TO COMMIT`** — the requested scope, all three lenses, and finding validation are
  complete with zero blocking findings. Approval does not authorize a commit.
- **`ESCALATE`** — only for a stalled review-fix cycle as defined in the protocol.
