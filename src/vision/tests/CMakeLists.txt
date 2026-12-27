howdy_add_native_test(
 howdy_face_matching_test
 native-face-matching
 face_matching_test.cpp
)
target_link_libraries(howdy_face_matching_test PRIVATE howdy_base howdy_support howdy_vision)

howdy_add_native_test(
 howdy_face_detection_test
 native-face-detection
 face_detection_test.cpp
)
target_link_libraries(howdy_face_detection_test PRIVATE howdy_vision
  howdy_support
)

howdy_add_native_test(
 howdy_face_encoding_test
 native-face-encoding
 face_encoding_test.cpp
)
target_link_libraries(howdy_face_encoding_test PRIVATE howdy_vision
  howdy_support
)

howdy_add_native_test(
 howdy_face_model_test
 native-face-model
 face_model_test.cpp
 face_model_environment_test.cpp
)
add_test(NAME native-face-model-pinned COMMAND howdy_face_model_test --pinned)
set_tests_properties(native-face-model-pinned PROPERTIES SKIP_RETURN_CODE 77)
target_link_libraries(
  howdy_face_model_test PRIVATE
    howdy_vision howdy_runtime_paths howdy_config_schema howdy_model_assets howdy_support
)

howdy_add_native_test(
 howdy_video_capture_test
 native-video-capture
 video_capture_test.cpp
)
target_link_libraries(howdy_video_capture_test PRIVATE howdy_vision
  howdy_base howdy_support
)

howdy_add_native_test(
 howdy_frame_processing_test
 native-frame-processing
 frame_processing_test.cpp
)
target_link_libraries(
  howdy_frame_processing_test PRIVATE
    howdy_vision howdy_base howdy_config_schema howdy_support
)

howdy_add_native_test(
 howdy_preview_engine_test
 native-preview-engine
 preview_engine_test.cpp
)
target_link_libraries(
  howdy_preview_engine_test PRIVATE
    howdy_vision howdy_base howdy_config_schema howdy_support
)

howdy_add_native_test(
 howdy_capture_exposure_test
 native-capture-exposure
 capture_exposure_test.cpp
)
target_link_libraries(howdy_capture_exposure_test PRIVATE howdy_vision
  howdy_base howdy_support
)

foreach(target IN ITEMS howdy_face_encoding_test howdy_face_model_test)
  target_include_directories(${target} PRIVATE ../src)
endforeach()
