# Config Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

## Boundaries

- `config_schema` is the single source of truth for option metadata and packaged defaults; generate
  packaged `config.ini` through `howdy_config_generator` rather than hand-editing defaults.
- Link consumers that only need typed values to `howdy_config_schema`, not
  `howdy_config`. Keep filesystem access, UID checks, INI parsing, and validation
  behind the loader and private `src/config/<component>/internal.hpp` headers; keep `INIReader` out
  of public headers.
- Keep INI text editing (`config_utils/key_file.cpp`) separate from filesystem transaction policy
  (`config_utils/file_ops.cpp`).
- Config writes and validation report typed results (`ConfigWriteStatus`, `ConfigValidationStatus` in
  `config_utils.hpp`). Decide on the status; messages are display text only.
- Use [`config_file`](../config_file/AGENTS.md) for secure opens, including editor reads.

## Invariants

- Validate the config `.lock` with `fstat` before `flock`: a regular file owned by the trusted
  owner with `st_nlink == 1` and no group/other permission bits. Fail closed with a reason instead
  of repairing it. After `flock`, fail closed unless the path still names the locked file.
- Reject a damaged config (blank, or holding a NUL byte) in `ConfigReader`, so every reader fails
  closed instead of running on defaults; a comments-only config stays valid. `howdy config` must
  still open a damaged config to repair it.
- Match inih line rules when changing `key_file.cpp`; the differential fuzz
  (`tests/config_key_file_fuzz*.cpp`) checks every update through `ConfigReader`. Match inih
  continuation rules when replacing a value, and refuse the update when a continuation
  line looks like an assignment or section header instead of erasing it.
- Refuse a value inih would not read back unchanged (surrounding whitespace, an inline comment)
  instead of storing something else than was asked for.
- Preserve secure path checks, locking, revalidation, expected-current-content stale detection,
  staged install, parent-directory sync, and `ConfigWriteStatus::kDurabilityUncertain` on
  post-rename sync failure.
- `LoadRuntimeConfigFromFd` walks no path, requires an explicit owner UID, requires a read-only
  non-`O_PATH` regular file with `st_nlink == 1` (concurrent unlink/replace fails closed), and reads
  positionally without advancing the shared file offset.
- The shared replacement transaction traces checks, staging, and terminal commit outcomes
  (INV-CFG-WRITE-001). Drive fault cases through both replacement and scalar update.
