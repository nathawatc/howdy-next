# Verify Installed PAM and Setuid Behavior

Run only with explicit user authorization on a trusted local checkout and build tree. Never run
this suite on GitHub Actions. Elevate only CTest.

1. Check that `/opt` is a real, root-owned directory without group or other write access.
   The selected user must not be able to write there. `/opt/howdy-installed-pam-e2e-local` must
   be absent, even as a dangling symlink. Stop if it exists. Do not remove an existing install.

2. Use a host that permits private mount namespaces, tmpfs and bind mounts, and setuid execution
   under `/opt`. `nosuid` or `no_new_privs` blocks the setuid probe. Check for `run0` and the
   utilities in `tests/e2e/installed_pam_setuid_e2e.sh`. Only `installed-pam-setuid-e2e` requires
   `pam_start_confdir`. `native-support-identity-root` needs a non-root `nobody` account.

3. Build `howdy-installed-e2e-artifacts` as a normal user with the preset's warnings as errors:

   ```sh
   cmake --preset e2e
   cmake --build --preset e2e --parallel "$(nproc)"
   ```

4. Use an existing non-root account with a resolvable primary group. Check that `USER` names
   that account. The suite uses `SUDO_USER` only when `HOWDY_E2E_USER` is unset.

   ```sh
   run0 --setenv=HOWDY_E2E_USER="$USER" ctest --preset e2e
   ```

5. Require all four tests in `tests/e2e/CMakeLists.txt` to pass without skips. Check that the
   suite removed the temporary prefix and runtime staging, including after a failure.
