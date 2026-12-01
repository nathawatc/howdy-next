# Storage Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Child:
[`src/user_model_store/AGENTS.md`](src/user_model_store/AGENTS.md). Related:
[`../config/AGENTS.md`](../config/AGENTS.md).

## Boundaries

- Shared model types and descriptor checks live in [`storage_readiness`](../storage_readiness/AGENTS.md).
- `user_model_codec` (`user_model_codec.cpp`, `user_model_codec/parsing.cpp`, private
  `user_model_codec/internal.hpp`) is private to `howdy_storage`; `user_models.cpp` exposes the
  descriptor-only `LoadUserModelsFromFd` entrypoint.
- Store construction, locking, and write transactions
  live in [`src/user_model_store/AGENTS.md`](src/user_model_store/AGENTS.md).

## Codec and Descriptor-Load Invariants

- Preserve JSON grammar, strict/non-strict parsing, numeric and nesting limits, model-count and
  encoding-count bounds, duplicate direct-key rejection, finite encoding validation, IDs,
  compatibility checks, and serialization format.
- `LoadUserModelsFromFd` enforces the `LoadRuntimeConfigFromFd` descriptor contract (see
  [`../config/AGENTS.md`](../config/AGENTS.md)) plus non-empty size (an empty model file is damaged
  storage).
- The transaction state table generates the diagram and names the expected rollback and fail-closed
  edges. The fault matrix checks the result, canonical model, staged files, and trace (INV-STO-001).
