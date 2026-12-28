# PAM Runtime

## Session and Helper

- Test repeated loads after both success and failure. Root PAM must open in process because the
  helper authorizes the real UID, which can differ from the account PAM authenticates.
- Require exactly one helper message followed by EOF before the deadline. Reject missing, extra,
  or malformed payloads and ancillary data. Reap and log the helper status without using it to decide
  the result. Keep the lifecycle together in `auth_helper_process`. Test waits through `wait.hpp`,
  not the private `HelperSpawn` plumbing.
- Exercise both transport paths against INV-RUNTIME-FD-001, including a descriptor inconsistent
  with model readiness. Keep the verified owners alive through authentication.

## Child Ownership

- Keep wait and signal fallbacks inside [TrackedChild](child_process.hpp) (INV-PAM-CHILD-001).
  Leave the host's signal policy and unrelated children alone.
- Require a positive PID and pidfd for compare. Only the helper can continue on socket evidence
  alone when already reaped. Test both loss before PID lookup and `PidfdErrorMeansChildGone`
  during pidfd acquisition.
- Test closed and reused pidfd slots, host reaping, and cleanup races for both children.
  Never block on a child that could not be signalled.

## Compare Launch and Result

- Test the [launch environment](compare_process/spawn.cpp) with hostile inherited variables,
  closed standard streams, and unrelated descriptors. Preserve both thread limits.
- Prefer the wait status. Only after `ECHILD` accept exactly one verdict byte on the private socket.
  Reject missing or extra data. A late exit or verdict must not override timeout
  (`CompareExit::kTimeoutReached`) or cancellation (`CompareExit::kAbort`).
- Treat `abort_if_ssh` as a convenience. Read the limitations and reopening criteria in
  `session_probe.cpp` before changing detection.
