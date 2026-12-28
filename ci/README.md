# CI Infrastructure

> **For maintainers only.**
>
> For local verification, follow [`verify-changes`](../.agents/skills/verify-changes/SKILL.md).
> Run the maintainer commands below from the repository root.

## Arch Linux

Build from the repository root. After installing packages, the image fetches YuNet and SFace
from the [OpenCV manifest](../src/model_assets/include/model_assets/opencv_model_manifest.hpp)
in a separate layer. It checks each size and SHA-256 before installing root-owned test fixtures
in `/opt/howdy-test-models`. Model notices and licenses are in `/usr/share/licenses/howdy-test-models/`.

Rebuild when the pins change. Native jobs verify the image files offline as `nobody` before
CTest; a stale image fails instead of downloading replacements. The fixtures are not installed
by normal builds or used by the production runtime.

### Fresh Build

```sh
podman build --pull=always --no-cache \
  -t ghcr.io/nathawatc/howdy-next/ci-archlinux:latest \
  -f ci/archlinux/Containerfile .
```

Run the [offline Arch image check](../.agents/skills/verify-changes/references/model-inference.md#arch-linux-ci-image)
before publishing.

### Push

```sh
podman push \
	--compression-format=zstd \
	--compression-level=20 \
	ghcr.io/nathawatc/howdy-next/ci-archlinux:latest
```

## Nix

The image tag follows `<nix-version>-<revision>` and must match `.github/workflows/ci.yml`.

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
