# Repository Guidelines

Standing rules for every change. Read the nearest nested `AGENTS.md` before editing a subsystem;
local guides add detail without relaxing these invariants.

## Map

- [`bin/AGENTS.md`](bin/AGENTS.md): executable and PAM entrypoints
- [`docs/AGENTS.md`](docs/AGENTS.md): generated man pages and the invariant registry
- [`tests/AGENTS.md`](tests/AGENTS.md): test targets, fixtures, and integration checks
- [`src/AGENTS.md`](src/AGENTS.md): native CLI, helpers, config, storage, vision, compare, and
  tests
- [`src/pam/AGENTS.md`](src/pam/AGENTS.md): PAM module, prompt handling, process runtime, translations, and
  tests
- [`ci/archlinux/AGENTS.md`](ci/archlinux/AGENTS.md): Arch Linux CI container, build workflow, and
  clang-tidy workflow
- [`ci/nix/AGENTS.md`](ci/nix/AGENTS.md): Nix CI container, flake, `nix/` derivations, and Nix
  workflow
- [`docs/INVARIANTS.md`](docs/INVARIANTS.md): registered invariants (`INV-`), upstream constraints
  (`UPS-`), module tiers, and the feature map

## Build and CMake

- Target CMake 3.31+ and C++23; build and test with `cmake --preset debug|release|asan|fuzz` and
  `ctest --preset <same>`, and finish every change with `cmake -P cmake/verify.cmake` (gates for
  the change's review tier; `verify-changes` skill). A test that cannot run instrumented (seccomp,
  rlimits, ELF dependency goldens, privileges) carries the `no-sanitizer` label, which the `asan`
  test preset excludes, with the reason in a comment.
- Resolve every pkg-config dependency through `howdy_pkg_check_modules()`
  (`cmake/howdy_pkg_config.cmake`) rather than `pkg_check_modules()` directly (header explains the
  CMake `Requires` bug).
- A CTest logical suite may span multiple translation units; inspect
  `src/<module>/tests/CMakeLists.txt` before assuming one file owns a suite.
- Cover every install-time path rule in `cmake/install_config.cmake.in` with a case in
  `tests/cmake/install_config_test.cmake` (`native-howdy-install-config`).

## Golden Artifacts

- `howdy_add_golden_test()` (`cmake/howdy_golden.cmake`, label `golden`) compares a generated
  artifact with a committed file: `DT_NEEDED` lists (`bin/*/golden/`), PAM exports, the compare
  seccomp listing (`src/compare_privileges/tests/golden/`), the staged install tree, and the CTest inventory
  (`tests/golden/`; superset, so tests may be added but not dropped or relabeled).
- Never hand-edit a golden. Regenerate with `HOWDY_UPDATE_GOLDENS=1 ctest --preset debug -L golden`
  and commit the diff with the change that caused it; the diff is the review surface.
- `howdy_check_forbidden_closure()` (`cmake/howdy_link_closure.cmake`) fails configuration when a
  forbidden target is in a link closure; extend its `FORBIDDEN` list instead of adding prose rules.

## Code and Layout

- Use `snake_case` for filenames, `kebab-case` for CTest names, and follow `.clang-tidy` for C++
  identifiers (`CamelCase` functions/methods/types, `kCamelCase` non-local/enum constants,
  `lower_case` variables/parameters/local constants with trailing `_` on private/protected members,
  `UPPER_CASE` macros); preserve tabs in C/C++ (`.clang-format`, `.editorconfig`).
- Define each module with one `howdy_add_module()` target. Its `src/` is private and
  `include/<module>/` is public. Declare direct includes through `PUBLIC_DEPS` for public
  headers or `PRIVATE_DEPS` for implementation. See INV-MOD-001–004 in the registry.
- Put each production component's implementation in `src/<module>/src/`. Keep subordinate
  files and private cross-TU contracts in `src/<module>/src/<component>/`. See
  [the entrypoint guide](bin/AGENTS.md) for executables and tools.
- Keep shared test headers in `src/<module>/tests/include/<module>_test/` or `tests/include/`.
  Use `howdy_add_module_testing` for explicit test-only seams that cross module boundaries.
- Prefer explicit dependency tables and callback structs over registries, DI containers, or
  virtual-interface frameworks.
- Fix `clang-tidy` findings in production. Use `base/best_effort.hpp` for tolerated exceptions
  and named fields or `base/strong_types.hpp` types for same-typed adjacent parameters.
  The repository checks allow exact suppressions at OS and ABI boundaries with an invariant tag.
  Review changes to suppression lists, the test budget, and the clang-tidy lock as Tier 2.
- Comment non-obvious *why* inline next to the code (rejected alternatives, security/ordering
  constraints, upstream workarounds) instead of narrating *what* code does or duplicating code-local
  rationale in `AGENTS.md`. A comment naming a workaround, temporary state, or known limitation
  carries the `INV-`/`UPS-` ID of its `docs/INVARIANTS.md` row; deferred-work markers never land.
- When a review or correction exposes a rule, encode it as a check, a type, or a dependency rule
  first; add prose (here, or a `judgement` row in `docs/INVARIANTS.md`) only when none can express
  it. `native-howdy-invariant-registry` keeps every row's cited tests and checks real.
- Update the nearest `AGENTS.md`, any affected `.agents/skills/*/SKILL.md`, and the
  `docs/INVARIANTS.md` rows in the same change whenever invariants, subsystem boundaries, or
  workflows change.

## Edge Cases

- **Pre-edit failure matrix:** Before writing or fixing code, enumerate the complete failure space
  across boundary inputs (empty, root/separator/trailing-slash, `.`/`..`, embedded `\0`, symlink or
  non-regular leaves, numeric/size limits), state transitions, syscall/TOCTOU races, and
  rollback/error paths, and audit every sibling entry point sharing that boundary in one pass.
- **Parse once at the boundary:** Parse, validate, and normalize raw primitives
  (`std::filesystem::path`, raw `int` fds, unvalidated strings) in one boundary parser/constructor
  that yields a validated type or owned handle, and pass only that representation across internal
  helpers (keep raw primitives at outer API or thin single-syscall edges). Call normalization and
  path splitting (`lexically_normal()`, `parent_path()`) in that single boundary function only.
  Comments asserting an earlier check made a helper safe (e.g., *"safe now that X ran"*) signal a
  broken boundary—encode the invariant in the validated type instead.
- **Invariant fix and regression lock:** On every bug or review finding, identify the broken system
  invariant before editing, repair the shared boundary parser/helper and all sibling callers
  uniformly rather than stacking localized symptom guards, and lock the fix with table-driven
  negative tests covering the entire malformed input or failure class across every affected entry
  point—not just the single reported case.
- **Boundary ownership:** Fix an edge case in code only when the fix closes the gap at the boundary
  that owns the invariant. When closing it in code would require userspace to re-derive kernel
  semantics (ptrace, credentials, signals, job control) or would only shift assumptions onto another
  caller, do not add a userspace workaround: document the known limitation and owning invariant
  inline at the owning boundary, enforce the contract there, and treat documented limitations as
  settled contracts during review unless the owning boundary changes.

## Security

- Use the [capability factories](docs/INVARIANTS.md#capabilities) for security paths, descriptors,
  and identities. The module boundary test and clang-tidy enforce the OS boundary and the public
  capability API rules.
- Fail closed on unexpected errors, malformed inputs, or privilege/ownership violations. Preserve
  privilege boundaries, ownership/mode checks, descriptor lifetimes, lock ordering, staged-file
  semantics, and durability handling; treat post-rename commit-sync failure as potentially
  committed.
- Use typed `RuntimeConfig`, `VideoConfig`, and `FaceConfig` at runtime boundaries; keep raw
  `ConfigReader` lookups inside config parsing/loading.

## Commits

Use Conventional Commits with imperative subjects (`fix(pam): ...`, `refactor(storage): ...`,
`test(config): ...`, `build(release): ...`). Cap subject lines at 72 characters (GitHub truncates
longer subjects). Push only when explicitly requested.
