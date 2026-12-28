# Configuration

- Link value-only consumers to the schema. Keep raw `ConfigReader` lookups inside parsing and
  loading. Use `ParseConfigFilePath` for config-specific diagnostics. When changing `INV-CFG-002`,
  inject replacement races on the opening thread and exercise editor reads too.
- Reject blank or NUL-containing content in `ConfigReader`, not at descriptor adoption. Accept
  comments alone. Keep damaged files editable through `howdy config`.

## Updates

- Keep INI edits in `key_file.cpp` separate from transactions in `file_ops.cpp`. Match inih line
  and continuation rules. Refuse ambiguous continuations that resemble assignments or section
  headers. Reject values that change on readback, including whitespace and inline comment cases.
- Use `AcquireValidatedLock` for `.lock`. Before `flock`, require a regular file with the trusted
  owner, one link, and no permissions for group or others. Reject unsafe locks without repair.
  After `flock`, verify that the path still names the locked file.
- Test replacement and scalar updates through the same fault matrix. Cover path revalidation,
  stale content, staging, rename, and parent sync. Assert typed statuses, including
  `ConfigWriteStatus::kDurabilityUncertain` after a failed post-rename sync. Never branch on messages.
