# Files and Enrollments

This guide covers `storage`, `enrollment`, and `files`.

- Open and check trusted paths only through `files`. When you change a check, test each function that
  opens a file or directory against symlinks, extra links, wrong owners, and wrong modes.
- For each new transaction step, add a failure to the storage tests. Check the returned error, the
  account's file, and the leftover files.
- Keep `CommitStateUncertain`, `DurabilityUncertain`, and `CleanupPending` apart. Each tells the user
  to do something different.
- Keep `clear` working on damaged files, so that users can always delete their data.
- Change `VERSION` in `enrollment` when the file format changes. Users must then enroll again.
