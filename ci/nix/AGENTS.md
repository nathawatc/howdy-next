# Nix CI Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md).

- Pin `nixos/nix` in [Containerfile](Containerfile). Keep the version in
  [ci.yml](../../.github/workflows/ci.yml) aligned and bump the `<nix-version>-<revision>`
  tag when the image changes.
- Root `ci-dependencies` and `ci-runtime` in the Nix store, never Howdy itself. Collect unneeded
  store paths in the prewarm layer. Keep the store separate from native ccache.
- Gate [offline checks](../internal/nix.sh) on prebuilt dependencies. Stale inputs require a new
  image, not a network fallback. Evaluate both systems without updating `flake.lock`. Build, test
  and install-check the `x86_64-linux` package in [the flake](../../flake.nix).
