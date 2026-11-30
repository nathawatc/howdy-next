# User-Model Store Guidelines

Parent: [`../../AGENTS.md`](../../AGENTS.md). Related:
[`../../../auth_helper/AGENTS.md`](../../../auth_helper/AGENTS.md).

## Boundaries

- `readiness.cpp` and `readiness/internal.hpp` build as `howdy_user_model_readiness`, the only
  storage library root PAM links (through `howdy_runtime_descriptors`). Keep
  `user_model_store/internal.hpp`, the codec, writers, and test-hook consumers out of
  `readiness.cpp`.
- Fault-injection hooks live in `storage/testing/` (`storage_testing/user_model_store_faults.hpp`).
  The private `UserModelStoreConfig` (`store_config.hpp`) embeds them, empty except in stores built
  by `MakeUserModelStoreWithFaults`, which only tests link (`howdy_storage_testing`, INV-STO-002).
- `transaction.cpp` owns the cohesive `Mutate` boundary (namespace lock -> secure open ->
  revalidation/identity check -> decide -> staged commit/exchange or move-aside removal ->
  rollback/cleanup -> durability); keep it in one auditable unit rather than splitting for LOC.
  Domain rules for append, verified remove, and snapshot-verified clear live in `mutations.cpp`.

## Invariants

- Configure `UserModelStore` at construction with a `UserModelLocation`
  `{models_dir, owner_uid, validation_root}` (`owner_uid = 0` in production via
  `UserModelStore::Production()`, `geteuid()` in tests). The runtime descriptor opener takes a
  location and calls `OpenUserModelDescriptor`, never a store. Keep
  owner UID explicit with no skip mode or global hook state; keep `Production()` env overrides out
  of PAM.
- Classify writer path-walk failures identically to `CheckReadiness`: security policy violations
  return `kInsecurePath`; walk errnos (`EACCES`, `EIO`) return `kParseError`.
- Keep every model path either absent or a committed model — never create a placeholder. Report any
  post-open path or lock-directory change as `kModelChanged`. Commit through `AtomicRename`
  (`support/atomic_files.hpp`) rather than raw `renameat2`, and report post-rename sync failure as
  `kDurabilityUncertain`.
- Lock only `.howdy-writers.lock` (`0600`, root-only) via `LockModelNamespace`. Never lock a model
  file (auth helper gives users read-only fds that can stall root writers) or the models directory
  (safety relies on `0750`).
- Check every opened model file through `ValidateOpenedModelFd` and add new file-validation rules
  there. Readers pass `EmptyModelPolicy::kReject`; writers and `InspectFile` pass `kAccept` so `clear`
  can remove damaged empty files.
- Keep `CheckReadiness` and `OpenRuntimeDescriptor` path-based (`lstat`) and fail closed.
