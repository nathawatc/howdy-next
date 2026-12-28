howdy_add_native_test(
 howdy_model_file_test
 native-model-file
 model_file_test.cpp
)
add_test(NAME native-model-file-permissions COMMAND howdy_model_file_test --permissions)
set_tests_properties(native-model-file-permissions PROPERTIES SKIP_RETURN_CODE 77)
target_link_libraries(howdy_model_file_test PRIVATE
 howdy_model_assets howdy_opencv
  howdy_support
)

howdy_add_native_test(
 howdy_model_provenance_test
 native-model-provenance
 opencv_model_provenance_test.cpp
)
target_link_libraries(howdy_model_provenance_test PRIVATE howdy_model_assets howdy_support)
target_compile_definitions(
 howdy_model_provenance_test
 PRIVATE "HOWDY_SOURCE_DIR=\"${PROJECT_SOURCE_DIR}\""
)
