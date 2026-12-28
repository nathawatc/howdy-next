# Verify the Nix Package Offline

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

Require `Prebuilt dependencies verified.` and a zero exit status for the whole run.
`ci/nix/check-prebuilt.sh` compares the dependency store path with the image metadata, then
checks the package inputs with `--max-jobs 0`. If it fails, stop and report the diagnostic to a
maintainer. Check the image tag and flake inputs before requesting a rebuild. Never bypass the
guard, fetch missing inputs, or update the lock file to make the check pass.
