# Privileged PAM/Setuid End-to-End Tests

Use the dedicated `/opt/howdy-installed-pam-e2e-local` prefix. Elevate only the privileged CTest
suite with `run0`.

## Steps

1. **Configure and build as a normal user**:

   ```sh
   cmake --preset e2e
   cmake --build --preset e2e --parallel "$(nproc)"
   ```

2. **Run the privileged suite** with `HOWDY_E2E_USER` set to an existing non-root account (the
   suite also accepts a valid non-root `SUDO_USER` from privilege wrappers):

   ```sh
   run0 --setenv=HOWDY_E2E_USER="$USER" ctest --preset e2e --no-tests=error
   ```

   The suite temporarily installs under the dedicated prefix and removes the installation and
   runtime staging on exit. On systems lacking `pam_start_confdir`, the tests exit 77 (`SKIP`).

## Done Criteria

- `howdy-installed-e2e-artifacts` builds with `-DHOWDY_WARNINGS_AS_ERRORS=ON` and zero errors.
- `installed-pam-setuid-e2e` and `installed-pam-setuid-install-environment` pass (not skipped) with
  0 failures, and `/opt/howdy-installed-pam-e2e-local` is cleaned up afterward.
