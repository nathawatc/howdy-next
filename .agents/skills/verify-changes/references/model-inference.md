# Pinned ONNX Inference

After the Debug build, set `HOWDY_FACE_MODEL_FIXTURE_DIR` to the absolute directory of existing
pinned models. Verify offline before running the focused test:

```sh
export HOWDY_FACE_MODEL_FIXTURE_DIR
build/debug/src/cli/tests/howdy_download_models_test --verify-fixtures "$HOWDY_FACE_MODEL_FIXTURE_DIR"
ctest --preset debug --no-tests=error -V -R '^native-face-model-pinned$'
```

Require both a passing test and the line `Pinned ONNX inference passed` in its verbose output.
An unset directory skips this case; a supplied invalid fixture fails it. `native-face-model`
runs independently without ONNX files. Use `--download-fixtures` only with explicit permission,
then repeat offline verification.
