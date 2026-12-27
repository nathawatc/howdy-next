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
   runtime staging on exit. Only `installed-pam-setuid-e2e` needs `pam_start_confdir`.

## Done Criteria

- `howdy-installed-e2e-artifacts` builds with `-DHOWDY_WARNINGS_AS_ERRORS=ON` and zero errors.
- `installed-pam-setuid-e2e`, `installed-pam-setuid-install-environment`, `native-support-identity-root`
  and `native-config-cli-owner-change` pass without skips. `/opt/howdy-installed-pam-e2e-local`
  is cleaned up afterward.
