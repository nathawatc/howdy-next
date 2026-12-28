---
name: format-code
description: Format and lint touched files. Use after editing C/C++, CMake, Markdown, or shell scripts, or when checking formatting and style.
---

# Format and Lint Touched Files

Run `git status --short` from the repository root. In Bash, set `files` to a nonempty array of
explicit touched paths for one file type at a time. Use `./` prefixes. Skip deletions, symlinks,
and paths under symlinked directories. Check for unrelated edits before formatting in place.

```bash
files=(./.agents/skills/format-code/SKILL.md)
rumdl fmt -- "${files[@]}" && rumdl check -- "${files[@]}"
```

For other file types, replace `files` and run the matching commands:

- C/C++: `clang-format -i -- "${files[@]}"`. Inspect the diff instead of using `--dry-run`.
  See the [LLVM workaround](../../../.clang-format).
- CMake: `neocmakelsp format -i -- "${files[@]}" && neocmakelsp lint -- "${files[@]}"`.
- Shell, including `completions/howdy`: `shfmt -w -- "${files[@]}" && shellcheck -- "${files[@]}"`.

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

Run only the requested pipelines. Stop on failure.

```bash
repo_files '*.cpp' '*.hpp' | xargs -0 -r clang-format -i --

repo_files '*CMakeLists.txt' '*.cmake' |
  xargs -0 -r sh -c 'neocmakelsp format -i -- "$@" && neocmakelsp lint -- "$@"' sh

repo_files '*.md' |
  xargs -0 -r sh -c 'rumdl fmt -- "$@" && rumdl check -- "$@"' sh

repo_files | xargs -0 -r shfmt -f=0 -- |
  xargs -0 -r sh -c 'shfmt -w -- "$@" && shellcheck -- "$@"' sh
```
