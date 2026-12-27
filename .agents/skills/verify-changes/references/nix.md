# Offline Nix Verification

Use Podman on x86_64 Linux with the workflow's Nix image already available locally. Keep the
checkout read-only and the network disabled. Check the prebuilt dependencies before evaluating
both Linux systems and running the x86_64 package tests and install checks.

```sh
NIX_IMAGE=$(awk '/image:.*ci-nix:/ { print $2; exit }' .github/workflows/ci.yml)
podman run --rm --pull=never --network=none -v "$PWD:/workspace:ro" -w /workspace \
  -e HOME=/root "$NIX_IMAGE" bash -euo pipefail -c '
  bash ci/nix/check-prebuilt.sh
  nix flake check --offline --no-update-lock-file --no-build --all-systems
  nix build --offline --no-update-lock-file --no-link --max-jobs auto --print-build-logs \
    .#checks.x86_64-linux.package
'
```

Require exit status 0. If `check-prebuilt.sh` fails, report that the image needs rebuilding.
[Building and publishing images](../../../../ci/README.md#nix) is for maintainers only.
