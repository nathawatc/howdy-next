howdy_add_native_test(
 howdy_model_file_test
 native-model-file
 ${PROJECT_SOURCE_DIR}/src/model_assets/tests/model_file_test.cpp
)
target_link_libraries(howdy_model_file_test PRIVATE
 howdy_model_file howdy_opencv)

howdy_add_native_test(
 howdy_model_provenance_test
 native-model-provenance
 ${PROJECT_SOURCE_DIR}/src/model_assets/tests/opencv_model_provenance_test.cpp
)
target_compile_definitions(
 howdy_model_provenance_test
 PRIVATE "HOWDY_SOURCE_DIR=\"${PROJECT_SOURCE_DIR}\""
)

howdy_add_native_test(
 howdy_user_models_test
 native-user-models
 user_models_test.cpp
 user_models_fd_load_test.cpp
 user_models_mutation_test.cpp
 user_models_failure_test.cpp
 user_models_verified_ops_test.cpp
)
target_link_libraries(howdy_user_models_test PRIVATE howdy_user_models howdy_storage_testing)

howdy_add_native_test(
 howdy_user_model_path_test
 native-user-model-path
 user_model_path_test.cpp
)

howdy_add_native_test(
 howdy_user_model_label_test
 native-user-model-label
 user_model_label_test.cpp
)

howdy_add_native_test(
 howdy_user_model_codec_test
 native-user-model-codec
 user_model_codec_test.cpp
 user_model_codec_parsing_test.cpp
 user_model_codec_document_test.cpp
 user_model_codec_limits_test.cpp
)
target_link_libraries(
 howdy_user_model_codec_test PRIVATE howdy_user_model_codec
)
