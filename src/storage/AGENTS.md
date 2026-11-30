# Storage Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Child:
[`src/user_model_store/AGENTS.md`](src/user_model_store/AGENTS.md). Related:
[`../config/AGENTS.md`](../config/AGENTS.md).

## Boundaries

- Public value/result headers (`include/storage/user_model_types.hpp`, `user_model_status.hpp`,
  `user_model_label.hpp`, `user_model_path.hpp`) stay lightweight and free of codec, locking,
  transaction, or filesystem-security dependencies.
- `user_model_codec` (`user_model_codec.cpp`, `user_model_codec/parsing.cpp`, private
  `user_model_codec/internal.hpp`) is internal to `howdy_user_models`; `user_models.cpp` exposes the
  descriptor-only `LoadUserModelsFromFd` entrypoint.
- Store construction, `howdy_user_model_readiness` PAM isolation, locking, and write transactions
  live in [`src/user_model_store/AGENTS.md`](src/user_model_store/AGENTS.md).

## Codec and Descriptor-Load Invariants

- Preserve JSON grammar, strict/non-strict parsing, numeric and nesting limits, model-count and
  encoding-count bounds, duplicate direct-key rejection, finite encoding validation, IDs,
  compatibility checks, and serialization format.
- `LoadUserModelsFromFd` enforces the `LoadRuntimeConfigFromFd` descriptor contract (see
  [`../config/AGENTS.md`](../config/AGENTS.md)) plus non-empty size (an empty model file is damaged
  storage).
