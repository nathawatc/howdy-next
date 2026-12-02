# Auth Helper Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Related: [`../config/AGENTS.md`](../config/AGENTS.md),
[`../storage_readiness/AGENTS.md`](../storage_readiness/AGENTS.md),
[`../pam/src/runtime/auth_helper_process/AGENTS.md`](../pam/src/runtime/auth_helper_process/AGENTS.md).

## Boundaries

- The setuid helper calls the shared [runtime descriptor opener](../runtime_descriptors/AGENTS.md).
- `bin/howdy_auth_helper/main.cpp` flushes output and calls `_exit` immediately after `command::Run`
  so static teardown never runs. `bin/howdy_auth_helper/CMakeLists.txt` enforces its forbidden link
  closure at configure time (INV-AUTH-001).

## Security Invariants

- `AuthorizedRequest` carries the real-UID and descriptor 3 contract (INV-AUTH-001,
  INV-PROTO-002).
- Rely on `runtime_paths` to ignore environment overrides while setuid so only installed paths
  open (INV-PATHS-002).
- Send strictly one `protocol/runtime_descriptor_message.hpp` message on fd 3 (send nothing when
  config fails to open). Report missing, insecure, or empty models as model states while still
  sending config so PAM decides eligibility; log guard failures and diagnostics to syslog because
  PAM redirects stdio to `/dev/null`.
