howdy_add_module(
  vision
  KIND domain
  SOURCES src/face_detection.cpp src/face_encoding.cpp src/face_model.cpp
          src/face_model/environment.cpp src/frame_processing.cpp src/preview_engine.cpp
          src/video_capture.cpp
  PUBLIC_DEPS howdy_opencv howdy_config_schema howdy_model_assets howdy_support howdy_base
)
howdy_check_forbidden_closure(
  howdy_vision RULE LAYER INVARIANT "INV-VISION-PATH-001: callers resolve model paths"
  DOCS "docs/INVARIANTS.md (INV-VISION-PATH-001)"
  FIX "pass a ValidatedModelAssetSet to FaceModel::Create"
  FORBIDDEN howdy_runtime_paths
)
