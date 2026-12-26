# CI Infrastructure

> **For maintainers only.**
>
> Contributors should use the local CI runner commands in
> [`../.agents/skills/run-local-ci/SKILL.md`](../.agents/skills/run-local-ci/SKILL.md). Run all
> commands below from the repository root.

## Workflows

[CI](../.github/workflows/ci.yml) defines the triggers and sidebar groups. Each group calls a
reusable workflow:

- [Arch Linux x86_64](../.github/workflows/ci-native.yml): native compiler and build-type matrix
- [Nix](../.github/workflows/ci-nix.yml): offline package verification
- [Code Quality](../.github/workflows/ci-quality.yml): incremental clang-tidy and libFuzzer

The native and quality workflows share the Arch runner and image defined in the caller.
[Toolchain package versions](toolchain_packages.sh) feed both ccache fingerprints.

## Arch Linux

### Fresh Build

```sh
podman build --pull=always --no-cache \
  -t ghcr.io/nathawatc/howdy-next/ci-archlinux:latest \
  -f ci/archlinux/Containerfile .
```

### Push

```sh
podman push \
	--compression-format=zstd \
	--compression-level=20 \
	ghcr.io/nathawatc/howdy-next/ci-archlinux:latest
```

## Nix

The image tag follows `<nix-version>-<revision>` and must match `.github/workflows/ci-nix.yml`.

### Fresh Build

```sh
podman build --pull=always --no-cache \
  -t ghcr.io/nathawatc/howdy-next/ci-nix:<nix-version>-<revision> \
  -f ci/nix/Containerfile .
```

### Push

```sh
podman push \
	--compression-format=zstd \
	--compression-level=20 \
	ghcr.io/nathawatc/howdy-next/ci-nix:<nix-version>-<revision>
```

Authenticate with `podman login ghcr.io` before pushing if needed.
