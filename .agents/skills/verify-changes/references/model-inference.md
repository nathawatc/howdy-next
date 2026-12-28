# Pinned ONNX Inference

## Local Fixtures

After the Debug build, set `HOWDY_FACE_MODEL_FIXTURE_DIR` to the absolute directory of existing
pinned models. Verify offline before running the focused test:

```sh
export HOWDY_FACE_MODEL_FIXTURE_DIR
build/debug/src/cli/tests/howdy_download_models_test --verify-fixtures "$HOWDY_FACE_MODEL_FIXTURE_DIR"
ctest --preset debug -V -R '^native-face-model-pinned$'
```

Require both a passing test and the line `Pinned ONNX inference passed` in its verbose output.
An unset directory skips this case; a supplied invalid fixture fails it. `native-face-model`
runs independently without ONNX files. Use `--download-fixtures` only with explicit permission,
then repeat offline verification.

## Arch Linux CI Image

Use the [locally built image](../../../../ci/README.md#arch-linux) from the repository root.
Set `image` to its local tag. Keep the checkout read-only and build outside it as `nobody`.
Use plain CTest here: the preset writes logs under `build/debug` even with `--test-dir`.

```sh
podman run --rm --pull=never --network=none --user nobody \
  -v "$PWD:/workspace:ro" -w /workspace -e HOME=/tmp \
  -e HOWDY_FACE_MODEL_FIXTURE_DIR=/opt/howdy-test-models "$image" bash -euo pipefail -c '
  cmake --preset debug -B /tmp/build -DHOWDY_USE_CCACHE=OFF
  cmake --build /tmp/build --parallel "$(nproc)" --target howdy_download_models_test howdy_face_model_test
  /tmp/build/src/cli/tests/howdy_download_models_test --verify-fixtures "$HOWDY_FACE_MODEL_FIXTURE_DIR"
  ctest --test-dir /tmp/build --no-tests=error -V -R "^native-face-model-pinned$" --output-junit ctest.xml
  python3 ci/check_ctest.py --pinned /tmp/build/ctest.xml
'
```

Require exit status 0. If fixture verification fails, rebuild the image with the current manifest;
do not download or repair models in the test container.
