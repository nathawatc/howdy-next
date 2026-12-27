# Incremental Clang-Tidy

Use the configured Debug build because Release fortification triggers false positives. Choose
`base` for the intended scope:

- Working tree (including staged and untracked files): `base=HEAD`.
- Feature branch: `base=$(git merge-base HEAD origin/main)` or use the actual target branch.
- Last commit: `base=HEAD~1`. For multiple commits, use the commit before the range.

For committed changes, require a valid base distinct from `HEAD`; stop if it cannot be resolved.
The script also includes local edits and runs a full scan for `.clang-tidy` changes.

```sh
base=$(git rev-parse --verify --end-of-options "${base}^{commit}")
cmake --build --preset debug --target howdy_version_metadata
cmake -DBUILD_DIR=build/debug -DBASE="$base" -P cmake/tidy_incremental.cmake
```
