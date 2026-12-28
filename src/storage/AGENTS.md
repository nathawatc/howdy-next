# User Models

- Keep path checks in `storage_readiness`. Use `CheckReadiness` for path readiness and
  `OpenUserModelDescriptor` for runtime access. Keep the codec private to `howdy_storage`.
- Distinguish missing storage, a zero-byte file, and `[]`. Runtime opens report zero bytes as
  `kInvalidStorage`. Reject the file on list and append. Preserve inspection and snapshot-verified
  `clear` so users can remove it. An empty JSON list yields `kNoModel`.
- For codec changes, test strict and non-strict JSON, duplicate direct keys, numeric and nesting
  limits, model and encoding counts, finite encodings, IDs, compatibility, and serialized output.

## Store Transactions

- Match writer path-walk errors to readiness. Distinguish failed identity checks from confirmed
  replacement. Preserve the [namespace lock](src/user_model_store/transaction.cpp) instead of
  locking a model or directory. Never create placeholder files.
- Keep `Mutate` in `transaction.cpp` responsible for locking through revalidation, commit, rollback,
  cleanup, and sync. Keep append, verified remove, and snapshot checks in `mutations.cpp`.
  Use `AtomicRename` for staged installs, exchanges, and move-aside removal.
- In the fault matrix, assert the result, canonical contents, and staged files after each failure.
  Distinguish `kCommitStateUncertain` from
  `kDurabilityUncertain` after a committed change fails to sync.
