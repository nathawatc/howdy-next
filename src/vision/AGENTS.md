# Capture and Inference

- Route configured cameras and CLI overrides through `ResolveCaptureDevice`. Validate `cv::Mat`
  frames before transformation or inference. Keep raw YuNet rows inside detection and face-model
  code. Report zero detections separately from invalid output and inference errors.
- Validate new model pairs or path overrides against the packaged YuNet and SFace pair on OpenCV 5.
- Preserve the [engine and warning workarounds](src/face_model/internal.hpp) for affected releases.
  Extend the filter only after reproducing the exact warning on a new release (UPS-001).
- Inject inference in preview, compare engine, and capture orchestration tests. Reserve model-backed
  inference tests for `FaceModel`.
