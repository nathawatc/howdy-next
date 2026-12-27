---
name: format-code
description: Format and lint touched files. Use after editing C/C++, CMake, Markdown, or shell scripts, or when checking formatting and style.
---

# Format and Lint Code

From the repository root, check `git status --short` and run only the branches for changed file
types. For C/C++, CMake, or shell sweeps, define this Bash helper in the same shell. It selects
tracked and non-ignored untracked files, excluding deleted paths and symlinks:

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

## Steps

1. **C/C++ (`*.cpp`, `*.hpp`)** — format in place using `.clang-format`:

   For focused edits, pass the touched paths to `clang-format -i --`. For a full sweep:

   ```bash
   repo_files '*.cpp' '*.hpp' | xargs -0 -r clang-format -i --
   ```

   Verify formatting by inspecting `git diff` (or comparing `clang-format` stdout against the file).
   Use `-i` rather than `--dry-run` or `--dry-run --Werror`, because LLVM 22 can emit false-positive
   no-op replacements under `SeparateDefinitionBlocks: Always` with `UseTab: ForIndentation` (see
   `.clang-format`).

2. **CMake (`*CMakeLists.txt`, `*.cmake`)** — format the full repository, then run all lint
   rules with `.neocmake.toml`:

   ```bash
   repo_files '*CMakeLists.txt' '*.cmake' |
     xargs -0 -r sh -c 'neocmakelsp format -i -- "$@" && neocmakelsp lint -- "$@"' sh
   ```

3. **Markdown (`*.md`)** — format and lint against `.rumdl.toml` and `.editorconfig`:

   ```sh
   rumdl fmt .
   rumdl check .
   ```

4. **Shell** — let `shfmt` identify scripts, including extensionless files such as
   `completions/howdy`. Format and lint the same paths:

   ```bash
   repo_files | xargs -0 -r shfmt -f=0 -- |
     xargs -0 -r sh -c 'shfmt -w -- "$@" && shellcheck -- "$@"' sh
   ```

## Done Criteria

- Every touched C/C++, CMake, Markdown, and shell file is formatted cleanly.
- Applicable linters exit 0 with zero diagnostics.
- Inspect `git diff` and new files for unintended changes.
