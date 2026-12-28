# CLI Dispatch and Commands

- Register commands in `command_catalog` and the `CommandMains` table. Inject the table at the
  executable boundary. Keep global syntax, help, and completion in `app`. Test dispatch through
  `HowdyDependencies`. Preserve status 0 for help, 2 for usage errors, and command-specific
  diagnostics and statuses for runtime failures.
- Validate command semantics on typed invocations. Expose only the command table. Keep commands
  in one file until a workflow needs a separate adapter. Inject policy dependencies and keep
  editor, capture, and environment access in production adapters. Share confirmation for `clear`
  and `remove`.

## Editor and Preview Privileges

- For a root session, resolve a non-root invoking user. Verify the permanent privilege drop before
  the editor runs. For `howdy test`, probe the user's home and runtime directory under temporary
  effective credentials before the permanent drop. Stop on any switch, restore, or drop failure.
- Install edits atomically against the original content. If edits may remain, retain the editing
  user's regular file and print its path, even after editor failure or death. Remove unsafe or
  unused copies. If the editor status is lost, always leave the path in place and report it.

## Models and Images

- Check all `download-models` callbacks before network or filesystem work. Keep download, full-file
  SHA-256 verification, staging, and atomic install together.
- Classify enrollment errors through `ClassifyEnrollmentCaptureFailure`. Validate the entire BGR
  batch in the snapshot writer. Report uncertain durability without a destructive retry.
