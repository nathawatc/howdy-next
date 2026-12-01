# User-Model Store Guidelines

Parent: [`../../AGENTS.md`](../../AGENTS.md). Related:
[`../../../auth_helper/AGENTS.md`](../../../auth_helper/AGENTS.md).

## Boundaries

- Fault-injection hooks live in `storage/testing/` (`storage_testing/user_model_store_faults.hpp`).
  The test factory maps them into the store's private overrides. Tests link
  `MakeUserModelStoreWithFaults` through the seam (`howdy_storage_testing`, INV-STO-002).
- `transaction.cpp` owns the cohesive `Mutate` boundary (namespace lock -> secure open ->
  revalidation/identity check -> decide -> staged commit/exchange or move-aside removal ->
  rollback/cleanup -> durability); keep it in one auditable unit rather than splitting for LOC.
  Domain rules for append, verified remove, and snapshot-verified clear live in `mutations.cpp`.

## Invariants

- Configure `UserModelStore` with `UserModelLocation` and an explicit trusted owner UID (zero in production,
  `geteuid()` in tests). Keep environment resolution in `UserModelStore::Production()`.
- Classify writer path-walk failures identically to `CheckReadiness`: security policy violations
  return `kInsecurePath`; walk errnos (`EACCES`, `EIO`) return `kParseError`.
- Keep every model path either absent or a committed model — never create a placeholder. Report any
  post-open path or lock-directory change as `kModelChanged`. Commit through `AtomicRename`
  (`support/atomic_files.hpp`) rather than raw `renameat2`, and report post-rename sync failure as
  `kDurabilityUncertain`.
- Acquire `.howdy-writers.lock` (`0600`, root-only) through `AcquireValidatedLock` via
  `LockModelNamespace`. Never lock a model
  file (auth helper gives users read-only fds that can stall root writers) or the models directory
  (safety relies on `0750`).
