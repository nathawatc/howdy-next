# Config Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

## Boundaries

- `config_schema` is the single source of truth for option metadata and packaged defaults; generate
  packaged `config.ini` through `howdy_config_generator` rather than hand-editing defaults.
- Link consumers that only need typed values to `howdy_runtime_config`, not
  `howdy_runtime_config_loader`. Keep filesystem access, UID checks, INI parsing, and validation
  behind the loader and private `src/config/<component>/internal.hpp` headers; keep `INIReader` out
  of public headers.
- Keep INI text editing (`config_utils/key_file.cpp`) separate from filesystem transaction policy
  (`config_utils/file_ops.cpp`).
- Config writes and validation report typed results (`ConfigWriteStatus`, `ConfigValidationStatus` in
  `config_utils.hpp`). Decide on the status; messages are display text only.
- `src/config_file` (`howdy_config_file`) owns the secure open for reading; its after-open,
  before-check race hook (`config_file_testing/open_hooks.hpp`) is reachable only by linking
  `howdy_config_file_testing`.

## Invariants

- `runtime_paths.cpp` honors `HOWDY_CONFIG`, `HOWDY_MODELS_DIR`, `HOWDY_USER_MODELS_DIR`, and
  `HOWDY_LOG_PATH` only while `geteuid() == getuid()` and `getegid() == getgid()` and via
  `secure_getenv()` (ignored when setuid, setgid, or `AT_SECURE`).
- Validate the config `.lock` with `fstat` before `flock`: a regular file owned by the trusted
  owner with `st_nlink == 1` and no group/other permission bits. Fail closed with a reason instead
  of repairing it. After `flock`, fail closed unless the path still names the locked file.
- Reject a damaged config (blank, or holding a NUL byte) in `ConfigReader`, so every reader fails
  closed instead of running on defaults; a comments-only config stays valid. `howdy config` must
  still open a damaged config to repair it.
- Match inih line rules when changing `key_file.cpp`; the differential fuzz
  (`tests/config/config_key_file_fuzz*.cpp`) checks every update through `ConfigReader`. Match inih
  continuation rules when replacing a value, and refuse the update when a continuation
  line looks like an assignment or section header instead of erasing it.
- Refuse a value inih would not read back unchanged (surrounding whitespace, an inline comment)
  instead of storing something else than was asked for.
- Preserve secure path checks, locking, revalidation, expected-current-content stale detection,
  staged install, parent-directory sync, and `ConfigWriteStatus::kDurabilityUncertain` on
  post-rename sync failure.
- Open the config by path through `OpenSecureConfigForRead`, as the runtime loader, the CLI editor
  and the runtime descriptor opener (setuid helper, root PAM) all do (INV-CFG-002): it looks again,
  up to four more times, at a file another write unlinked meanwhile, and refuses anything else that
  fails its check. `native-config-entry-points` runs one malformed-config matrix through both the
  loader and the descriptor opener.
- `LoadRuntimeConfigFromFd` walks no path, requires an explicit owner UID, requires a read-only
  non-`O_PATH` regular file with `st_nlink == 1` (concurrent unlink/replace fails closed), and reads
  positionally without advancing the shared file offset.
