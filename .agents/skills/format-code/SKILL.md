---
name: format-code
description: Format and lint touched files. Use after editing Rust or Markdown, or when checking formatting and style.
---

# Format and Lint Touched Files

Run `git status --short` from the repository root. In Bash, set `files` to a nonempty array of
explicit touched paths for one file type at a time. Use `./` prefixes. Skip deletions, symlinks,
and paths under symlinked directories. Check for unrelated edits before formatting in place.

```bash
files=(./.agents/skills/format-code/SKILL.md)
rumdl fmt -- "${files[@]}" && rumdl check -- "${files[@]}"
```

For Rust, run `cargo fmt --all`, then both Clippy runs in
[verify-changes](../verify-changes/SKILL.md).

Require zero diagnostics. Inspect `git diff` and new files for unintended changes.

## Sweep Only When Requested

Define this helper in the same Bash session. It selects tracked and non-ignored untracked files.

```bash
set -o pipefail
repo_files() {
  local path parent
  git ls-files -z --cached --others --exclude-standard -- "$@" |
    while IFS= read -r -d '' path; do
      # A tracked directory may have been replaced by a symlink.
      parent=$path
      while [[ $parent == */* ]]; do
        parent=${parent%/*}
        if [[ -L $parent ]]; then continue 2; fi
      done
      if [[ -f $path && ! -L $path ]]; then printf './%s\0' "$path"; fi
    done
}
```

Run the pipeline only when requested. Stop on failure.

```bash
repo_files '*.md' |
  xargs -0 -r sh -c 'rumdl fmt -- "$@" && rumdl check -- "$@"' sh
```
