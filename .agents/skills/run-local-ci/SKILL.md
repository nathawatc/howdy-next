---
name: run-local-ci
description: Run CI checks locally in Podman containers. Use when reproducing or validating Arch Linux CI builds, containerized clang-tidy, fuzzing, or offline Nix package checks.
---

# Run Local CI

Run all commands from the repository root. The Arch image comes from `.github/workflows/ci.yml`,
which calls `ci-native.yml` for the build matrix and `ci-quality.yml` for clang-tidy and libFuzzer.
Arch commands mount the source read-only with an isolated `0755` `tmpfs` for `/workspace/build`
(`notmpcopyup` avoids copying the host build tree). Native and fuzz tests run as `nobody` via
`setpriv`.

## Arch Native Verification

Select `PRESET=release|debug|asan` and `CC`/`CXX` (`gcc`/`g++` or `clang`/`clang++`).

```sh
ARCH_IMAGE=$(awk '/image:.*ci-archlinux:/ { print $2; exit }' .github/workflows/ci.yml)
PRESET=release CC=gcc CXX=g++
podman run --rm -i \
  -v "$PWD:/workspace:ro" \
  --mount type=tmpfs,destination=/workspace/build,tmpfs-mode=0755,notmpcopyup \
  --mount type=tmpfs,destination=/tmp/ccache,tmpfs-mode=0755 \
  --mount type=tmpfs,destination=/tmp/ci-home,tmpfs-mode=0700 \
  --mount type=tmpfs,destination=/tmp/ci-artifacts,tmpfs-mode=0755 \
  -e PRESET="$PRESET" -e CC="$CC" -e CXX="$CXX" \
  -w /workspace "$ARCH_IMAGE" bash -euo pipefail -s <<'EOF'
ci_uid=$(id -u nobody)
ci_gid=$(id -g nobody)
chown "$ci_uid:$ci_gid" /workspace/build /tmp/ccache /tmp/ci-home /tmp/ci-artifacts
git config --system --add safe.directory /workspace
setpriv --reuid="$ci_uid" --regid="$ci_gid" --init-groups \
  env HOME=/tmp/ci-home CCACHE_DIR=/tmp/ccache CCACHE_MAXSIZE=200M CCACHE_COMPRESS=1 \
  bash -euo pipefail -c '
    cmake --preset "$PRESET" -DHOWDY_WARNINGS_AS_ERRORS=ON
    cmake --build --preset "$PRESET" --parallel "$(nproc)"
    ctest --preset "$PRESET" --no-tests=error --output-junit /tmp/ci-artifacts/ctest.xml
  '
python3 - /tmp/ci-artifacts/ctest.xml <<'PY'
import sys, xml.etree.ElementTree as ET
root = ET.parse(sys.argv[1]).getroot()
if root.tag != "testsuite":
    sys.exit(f"Unexpected JUnit root element: {root.tag}")
tests = int(root.attrib["tests"])
skipped = int(root.attrib["skipped"])
disabled = int(root.attrib.get("disabled", "0"))
failures = int(root.attrib["failures"])
errors = int(root.attrib.get("errors", "0"))
if tests < 1 or skipped != 0 or disabled != 0 or failures != 0 or errors != 0:
    sys.exit(
        f"Invalid CTest JUnit summary: tests={tests} skipped={skipped} "
        f"disabled={disabled} failures={failures} errors={errors}"
    )
PY
EOF
```

Local runs stay offline by default. To reproduce native CI’s pinned inference check, mount a
verified model directory with `-v /absolute/path/to/models:/fixtures:ro` and pass
`-e HOWDY_FACE_MODEL_FIXTURE_DIR=/fixtures` to `podman run`. Inside the non-root shell, before
CTest, run `"build/$PRESET/src/cli/tests/howdy_download_models_test" --verify-fixtures /fixtures`.
Check `native-face-model`’s JUnit output for `Pinned ONNX inference passed`.

## Fuzzing

Builds both libFuzzer targets and both fixed-input replay test targets under the `fuzz` preset,
runs the replay tests via CTest, and then runs each fuzzer for `-max_total_time=60`.

```sh
ARCH_IMAGE=$(awk '/image:.*ci-archlinux:/ { print $2; exit }' .github/workflows/ci.yml)
podman run --rm -i \
  -v "$PWD:/workspace:ro" \
  --mount type=tmpfs,destination=/workspace/build,tmpfs-mode=0755,notmpcopyup \
  --mount type=tmpfs,destination=/tmp/ccache,tmpfs-mode=0755 \
  --mount type=tmpfs,destination=/tmp/ci-home,tmpfs-mode=0700 \
  --mount type=tmpfs,destination=/tmp/ci-artifacts,tmpfs-mode=0755 \
  -w /workspace "$ARCH_IMAGE" bash -euo pipefail -s <<'EOF'
ci_uid=$(id -u nobody)
ci_gid=$(id -g nobody)
chown "$ci_uid:$ci_gid" /workspace/build /tmp/ccache /tmp/ci-home /tmp/ci-artifacts
git config --system --add safe.directory /workspace
setpriv --reuid="$ci_uid" --regid="$ci_gid" --init-groups \
  env HOME=/tmp/ci-home CCACHE_DIR=/tmp/ccache CCACHE_MAXSIZE=100M CCACHE_COMPRESS=1 \
  CC=clang CXX=clang++ \
  bash -euo pipefail -c '
    cmake --preset fuzz -DHOWDY_WARNINGS_AS_ERRORS=ON
    cmake --build --preset fuzz --target \
      howdy_runtime_descriptor_message_fuzzer \
      howdy_config_key_file_fuzzer \
      howdy_runtime_descriptor_message_fuzz_replay \
      howdy_config_key_file_fuzz_replay \
      --parallel "$(nproc)"
    ctest --preset fuzz --no-tests=error -R "fuzz-replay$" \
      --output-junit /tmp/ci-artifacts/ctest.xml
  '
python3 - /tmp/ci-artifacts/ctest.xml <<'PY'
import sys, xml.etree.ElementTree as ET
root = ET.parse(sys.argv[1]).getroot()
if root.tag != "testsuite":
    sys.exit(f"Unexpected JUnit root element: {root.tag}")
tests = int(root.attrib["tests"])
skipped = int(root.attrib["skipped"])
disabled = int(root.attrib.get("disabled", "0"))
failures = int(root.attrib["failures"])
errors = int(root.attrib.get("errors", "0"))
if tests < 1 or skipped != 0 or disabled != 0 or failures != 0 or errors != 0:
    sys.exit(
        f"Invalid CTest JUnit summary: tests={tests} skipped={skipped} "
        f"disabled={disabled} failures={failures} errors={errors}"
    )
PY
setpriv --reuid="$ci_uid" --regid="$ci_gid" --init-groups \
  env HOME=/tmp/ci-home \
  bash -euo pipefail -c '
    for target in howdy_runtime_descriptor_message_fuzzer howdy_config_key_file_fuzzer; do
      mkdir -p "build/fuzz/corpus/$target" "/tmp/ci-artifacts/$target"
      ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
        timeout --foreground --kill-after=5s 75s \
        "./build/fuzz/fuzzers/$target" \
        -max_total_time=60 -artifact_prefix="/tmp/ci-artifacts/$target/" \
        "build/fuzz/corpus/$target"
    done
  '
EOF
```

## Incremental Clang-Tidy

Pass a base commit (for example `BASE="$(git merge-base HEAD origin/main)"` on a branch or
`BASE=HEAD~1` on `main`).

```sh
ARCH_IMAGE=$(awk '/image:.*ci-archlinux:/ { print $2; exit }' .github/workflows/ci.yml)
BASE="$(git rev-parse HEAD~1)"
podman run --rm \
  -v "$PWD:/workspace:ro" \
  --mount type=tmpfs,destination=/workspace/build,tmpfs-mode=0755,notmpcopyup \
  -e BASE="$BASE" \
  -w /workspace "$ARCH_IMAGE" bash -euo pipefail -c '
    git config --system --add safe.directory /workspace
    cmake --preset debug
    cmake --build --preset debug --target howdy_version_metadata
    cmake -DBUILD_DIR=build/debug -DBASE="$BASE" -P cmake/tidy_incremental.cmake
  '
```

## Nix Offline Verification

The Nix image contains prebuilt `ci-dependencies` and `ci-runtime`. Keep the network disabled and
run `ci/nix/check-prebuilt.sh` before offline flake and package checks.

```sh
NIX_IMAGE=$(awk '/image:.*ci-nix:/ { print $2; exit }' .github/workflows/ci-nix.yml)
podman run --rm --network=none -v "$PWD:/workspace:ro" -w /workspace "$NIX_IMAGE" bash -euo pipefail -c '
  bash ci/nix/check-prebuilt.sh
  nix flake check --offline --no-update-lock-file --no-build --all-systems
  nix build --offline --no-update-lock-file --no-link --max-jobs auto --print-build-logs \
    .#checks.x86_64-linux.package
'
```

## Done Criteria

- The selected container command exits 0.
- Normal tests run as non-root (`nobody`), discover tests (`--no-tests=error`), and skip none.
- Both fuzz targets and both fixed-input replay tests run when fuzzing is selected.
- If `check-prebuilt.sh` fails or Arch dependencies changed, report that the maintainer image needs
  rebuilding; image build and push commands remain maintainer-only in `ci/README.md`.
