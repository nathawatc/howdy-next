# Run Incremental Clang-Tidy

Use native `clang-tidy`, `clang-scan-deps`, and `xargs` with the Debug build because Release
fortification triggers false positives. For the entire database use `-DFULL=ON` instead of
`-DBASE=...` in the command below. For incremental checks choose `base` for the intended scope:

- Working tree (including staged and untracked files): `base=HEAD`.
- Feature branch: `base=$(git merge-base HEAD origin/main)` or use the actual target branch.
- Last commit: `base=HEAD~1`. For multiple commits, use the commit before the range.

For committed changes, require a valid base distinct from `HEAD`; stop if it cannot be resolved.
Use a clean checkout to isolate a commit range. The script compares the working tree with `base`
and adds non-ignored untracked files. It watches `.clang-tidy`, `src/`, `bin/`, `tools/`, `tests/`,
and `ci/`, except `tests/cmake/fixtures/`.

A watched `.clang-tidy` change selects the full compilation database. Otherwise, `clang-scan-deps`
selects changed sources and translation units that include changed headers. If a changed source
is absent from the database, check the target registration and refresh Debug. A deleted source
can also trigger this error. Report it rather than narrowing the comparison.

```sh
base=$(git rev-parse --verify --end-of-options "${base}^{commit}")
cmake --build --preset debug --target howdy_version_metadata
cmake -DBUILD_DIR=build/debug -DBASE="$base" -P cmake/tidy_incremental.cmake
```
