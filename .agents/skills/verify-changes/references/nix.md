# Verify the Nix Package Offline

On x86_64 Linux, use the local image named by the [Nix job](../../../../.github/workflows/ci.yml).
Set `NIX_IMAGE` to that reference. Use a clean checkout with all new source files included in the
flake. Git-backed flakes omit untracked files.

```sh
podman run --rm --pull=never --network=none -v "$PWD:/workspace:ro" -w /workspace \
  "${NIX_IMAGE:?Select the local Nix image}" bash ci/nix/verify.sh
```

Require `Prebuilt dependencies verified.` and a successful exit. The [Nix check](../../../../ci/nix/verify.sh)
verifies the actual build inputs, evaluates both systems and builds the x86_64 package and module
checks. On stale inputs, request an [image refresh](../../maintain-ci-images/SKILL.md). Do not
update the lock file or fetch missing inputs during verification.
