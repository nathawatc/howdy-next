# Summary

<!-- What changes and why. Name the docs/INVARIANTS.md rows this change adds or touches. -->

## Verification

<!-- Run `cmake -P cmake/verify.cmake` and paste build/verify/report.md below. -->

- [ ] `cmake -P cmake/verify.cmake` ends with `RESULT=PASS`
- [ ] Golden diffs, if any, are intended and reviewed

## Tier 2 Evidence

<!--
For PAM, helper, binary, or install changes, run the privileged suite and paste the line from
build/verify/report.md:
run0 --setenv=HOWDY_E2E_USER="$USER" cmake -DGATES=G10 -P cmake/verify.cmake
-->

e2e-summary-sha256:
