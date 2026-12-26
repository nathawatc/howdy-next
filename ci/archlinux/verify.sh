#!/usr/bin/env bash
set -euo pipefail

pinned_models=${PINNED_MODELS-0}
if [[ $pinned_models != 0 && $pinned_models != 1 ]]; then
	echo 'PINNED_MODELS must be 0 or 1' >&2
	exit 1
fi

arch=$(uname -m)
image=$(awk -v arch="$arch" '
	$1 == "image:" { image = $NF }
	$1 == "architecture:" && $NF == arch { print image; exit }
' .github/workflows/ci.yml)
: "${image:?No native CI image for $arch}"

podman run --rm -i \
	-v "$PWD:/workspace:ro" \
	--mount type=tmpfs,destination=/workspace/build,tmpfs-mode=0755,notmpcopyup \
	--mount type=tmpfs,destination=/tmp/ccache,tmpfs-mode=0755 \
	--mount type=tmpfs,destination=/tmp/ci-home,tmpfs-mode=0700 \
	--mount type=tmpfs,destination=/tmp/ci-artifacts,tmpfs-mode=0755 \
	-e HOST_ARCH="$arch" -e PRESET="$1" -e CC="$2" -e CXX="$3" \
	-e PINNED_MODELS="$pinned_models" \
	-w /workspace "$image" bash -euo pipefail -s << 'EOF'
test "$(uname -m)" = "$HOST_ARCH"
ci_uid=$(id -u nobody)
ci_gid=$(id -g nobody)
test "$ci_uid" -ne 0
chown "$ci_uid:$ci_gid" /workspace/build /tmp/ccache /tmp/ci-home /tmp/ci-artifacts
git config --system --add safe.directory /workspace
setpriv --reuid="$ci_uid" --regid="$ci_gid" --init-groups \
  env HOME=/tmp/ci-home CCACHE_DIR=/tmp/ccache CCACHE_MAXSIZE=200M CCACHE_COMPRESS=1 \
  bash -euo pipefail -c '
    test "$(id -u)" -ne 0
    cmake --preset "$PRESET" -DHOWDY_WARNINGS_AS_ERRORS=ON
    cmake --build --preset "$PRESET" --parallel "$(nproc)"
    if [[ $PINNED_MODELS == 1 ]]; then
      export HOWDY_FACE_MODEL_FIXTURE_DIR=/tmp/howdy-face-models
      mkdir -m 0755 "$HOWDY_FACE_MODEL_FIXTURE_DIR"
      for mode in --download-fixtures --verify-fixtures; do
        "build/$PRESET/src/cli/tests/howdy_download_models_test" "$mode" "$HOWDY_FACE_MODEL_FIXTURE_DIR"
      done
    fi
    ctest --preset "$PRESET" --no-tests=error --output-junit /tmp/ci-artifacts/ctest.xml
  '
python3 - /tmp/ci-artifacts/ctest.xml <<'PY'
import os, sys, xml.etree.ElementTree as ET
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
if os.environ["PINNED_MODELS"] == "1":
    output = root.findtext("testcase[@name='native-face-model']/system-out", "")
    if "Pinned ONNX inference passed" not in output.splitlines():
        sys.exit("native-face-model did not run pinned ONNX inference")
PY
EOF
