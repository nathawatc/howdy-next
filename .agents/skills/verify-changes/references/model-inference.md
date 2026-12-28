# Verify Pinned ONNX Inference

## Check Local Fixtures

After the Debug build, set `HOWDY_FACE_MODEL_FIXTURE_DIR` to the absolute directory of existing
pinned models. Verify offline before running the focused test:

```sh
: "${HOWDY_FACE_MODEL_FIXTURE_DIR:?Set the absolute fixture directory}"
export HOWDY_FACE_MODEL_FIXTURE_DIR
build/debug/src/cli/tests/howdy_download_models_test --verify-fixtures "$HOWDY_FACE_MODEL_FIXTURE_DIR"
ctest --preset debug -V -R '^native-face-model-pinned$'
```

Require both a passing test and the line `Pinned ONNX inference passed` in its verbose output.
An unset directory skips this case; a supplied invalid fixture fails it. `native-face-model`
runs independently without ONNX files. Use `--download-fixtures` only with explicit permission,
then repeat offline verification.

## Check the Arch Linux CI Image

From the repository root, use the local image for the host architecture. Create the mount point
first. Keep the checkout read-only and start with an empty build directory to avoid host caches.

```sh
mkdir -p build
podman run --rm --pull=never --network=none -v "$PWD:/workspace:ro" -w /workspace \
  --mount type=tmpfs,destination=/workspace/build,tmpfs-mode=1777,notmpcopyup \
  --user nobody -e HOME=/tmp -e HOWDY_FACE_MODEL_FIXTURE_DIR=/opt/howdy-test-models \
  ghcr.io/nathawatc/howdy-next/ci-archlinux:latest bash ci/test.sh image
```

This verifies the fixture hashes before pinned inference. For full CI parity, run the [native job](../../../../.github/workflows/ci.yml)
configure, build and test commands inside the same kind of container with the selected `CC`, `CXX`,
`PRESET` and a writable artifact directory. If fixture verification fails, rebuild the image with
the current manifest. Do not download or repair models in the test container.
