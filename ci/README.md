# CI Infrastructure

> **For maintainers only.**
>
> Contributors should use the local CI runner commands in
> [`../.agents/skills/run-local-ci/SKILL.md`](../.agents/skills/run-local-ci/SKILL.md). Run all
> commands below from the repository root.

## Workflows

[CI](../.github/workflows/ci.yml) defines the triggers and sidebar groups. Each group calls a
reusable workflow:

- [Arch Linux x86_64 and Arch Linux ARM](../.github/workflows/ci-native.yml): two native groups,
  each running GCC and Clang Release and Debug, plus Clang ASan + UBSan
- [Nix](../.github/workflows/ci-nix.yml): offline package verification
- [Code Quality](../.github/workflows/ci-quality.yml): incremental clang-tidy and libFuzzer

The caller selects the runner and image. Code Quality stays on x86_64. Both native groups use
[the same package fingerprint](toolchain_packages.sh), with separate compiler caches and diagnostics
per architecture and build. Only x86_64 GCC Release saves the shared ONNX cache on pushes to `main`.

## Arch Linux

### Base Image Trust

Review new bases separately from routine rebuilds. x86_64 uses `docker.io/library/archlinux:latest`.
Check the upstream build and keyring initialization, verify layer digests and inspect **each layer**
for private keys, revocation certificates and nonempty `secring.gpg`. Later deletions cannot remove
secrets from earlier layers. Stop on any exposure or unverified trust.

Before updating the [ARM Containerfile](archlinuxarm/Containerfile):

1. Resolve [lfdevs/archlinuxarm:base-devel](https://github.com/lfdevs/archlinuxarm-docker) to its
   `linux/arm64` manifest. Review that revision's rootfs exclusions and layers as above.
2. Match the public keyring against the [official ARM signing key](https://archlinuxarm.org/about/package-signing)
   (`68B3537F39A313B3E574D06777193F152BDBE6A6`) and verify signed ARM packages with it.
   Do not reinitialize or repopulate the keyring.
3. Pin the verified manifest digest in `FROM`, not the mutable tag or multi-platform index.

### Fresh Build

Run the matching command on native hardware, without emulation. Both images use
[shared provisioning](archlinux/provision.sh) to enforce signature policy, upgrade the system,
install binary dependencies, generate locales and reject private signing material in one layer.

**x86_64:**

```sh
IMAGE=$(awk '/image:.*ci-archlinux:/ {print $NF; exit}' .github/workflows/ci.yml)
podman build --pull=always --no-cache -t "$IMAGE" -f ci/archlinux/Containerfile .
```

**AArch64:**

```sh
IMAGE=$(awk '/image:.*ci-archlinuxarm:/ {print $NF; exit}' .github/workflows/ci.yml)
podman build --platform linux/arm64 --pull=always --no-cache \
  -t "$IMAGE" -f ci/archlinuxarm/Containerfile .
```

### Verify

```sh
podman image inspect --format '{{.Os}}/{{.Architecture}} {{.Size}}' "$IMAGE"
```

Confirm the expected platform and run all five configurations with pinned models using
[Arch Native Verification](../.agents/skills/run-local-ci/SKILL.md#arch-native-verification).
Compare test discovery and results across architectures for matching presets. Do not publish on
failure.

### Push

```sh
podman push --compression-format=zstd --compression-level=20 "$IMAGE"
```

Confirm the runner can pull the published image before pushing a workflow that references it.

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
