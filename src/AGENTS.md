# Howdy Package Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

## Subsystems

- [`app/AGENTS.md`](app/AGENTS.md): CLI dispatch, command catalog, completion
- [`auth_helper/AGENTS.md`](auth_helper/AGENTS.md): setuid helper that opens runtime
  descriptors
- [`cli/AGENTS.md`](cli/AGENTS.md): user-facing subcommands
- [`compare/AGENTS.md`](compare/AGENTS.md): compare process orchestration
- [`compare_sandbox/AGENTS.md`](compare_sandbox/AGENTS.md): tracing and resource limits
- [`compare_privileges/AGENTS.md`](compare_privileges/AGENTS.md): credentials and seccomp
- [`config/AGENTS.md`](config/AGENTS.md): config schema, loader, secure writes
- [`config_file/AGENTS.md`](config_file/AGENTS.md): verified config opens and descriptor adoption
- [`runtime_descriptors/AGENTS.md`](runtime_descriptors/AGENTS.md): shared runtime file opener
- [`storage/AGENTS.md`](storage/AGENTS.md): user-model codec, fd loader, and store
- [`storage_readiness/AGENTS.md`](storage_readiness/AGENTS.md): model path checks and descriptors
- [`vision/AGENTS.md`](vision/AGENTS.md): camera capture, OpenCV 5 DNN pipeline, preview
- [`../tests/AGENTS.md`](../tests/AGENTS.md): native test layout, fuzzers, and fixtures

## Package Invariants

- Keep direct POSIX and Linux operations in the owning OS boundary. Clang-tidy checks system
  headers and direct OS calls (INV-MOD-005). The `native-howdy-module-boundaries` test checks
  raw security parameters (INV-MOD-006).
- Use the factories in [the capability index](../docs/INVARIANTS.md#capabilities) at trust
  boundaries. Runtime path overrides supply `AbsolutePath` values or a lexical error.
- Reuse `support/fd_io.hpp`, `support/atomic_files.hpp`, and `support/file_security.hpp` for bounded
  I/O, staged files, and secure paths.
- Pass paths unnormalized into `file_security.hpp` public entry points (`*DirectoryTree`,
  `*FileParent`, `*WithDirectory`) so the boundary rejects relative, NUL, and `..` paths. Inside
  `support/src/file_security/`, parse and normalize the target and
  `ValidationRoot` once in one boundary parser into a validated target type; internal helpers
  consume that validated target instead of raw `std::filesystem::path` and never repeat
  `lexically_normal()`, `parent_path()`, or target-gate checks.
- Pass owned descriptors as `ScopedFd` across internal `howdy` helpers (reserve borrowed raw `int`
  fds for thin single-syscall wrappers such as `fd_io.hpp`, `CheckSecureFd`, and `CheckReadOnlyFd`).
  When changing path-security logic, verify every sibling `file_security.hpp` entry point against a
  shared table-driven negative matrix: universal malformed paths (`""`, `"."`, `".."`, relative,
  `..` components, embedded `\0`), file-only malformed paths (`"/"`, `"//"`, trailing `/` or `/.`),
  directory symlink leaves (including with trailing `/` or `/.`, since directory targets and
  `ValidationRoot` intentionally normalize `.` and trailing separators), and out-of-root/symlink
  ancestors for tree entry points.
- Route configured camera paths and CLI overrides through `ResolveCaptureDevice` (INV-CAP-001).
- Load OpenCV model buffers through `model_assets/validated_model_asset.hpp` (validated
  directory/FD, trust metadata, and exact manifest size) before inference; keep full-file SHA-256
  verification in `download-models` (INV-MODEL-001).
- Cross-process wire formats live in `include/protocol/` (`runtime_descriptor_message.hpp`,
  `compare_descriptors.hpp`, `compare_verdict.hpp`); use their shared constants/codec and reject any
  deviation.
- `config_schema` owns the typed config values and defaults. `runtime_paths` owns environment
  overrides and installed-path fallback (INV-PATHS-002).
- The pure `howdy_docs_reference` library in `src/docs` renders the command and configuration
  catalogs. `docs/CMakeLists.txt` owns `howdy_docs`, which composes the three installed man pages
  from the rendered references and `docs/man/*.in`. Edit the catalogs, schema, or templates.
