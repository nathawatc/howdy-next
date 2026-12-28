howdy_add_native_test(
 howdy_user_models_test
 native-user-models
 user_models_test.cpp
 user_models_fd_load_test.cpp
 user_models_mutation_test.cpp
 user_models_failure_test.cpp
 user_models_verified_ops_test.cpp
)
target_link_libraries(howdy_user_models_test PRIVATE howdy_storage howdy_storage_testing
  howdy_base howdy_storage_readiness howdy_support
)

add_test(NAME native-user-models-permissions COMMAND howdy_user_models_test --permissions)
add_test(NAME native-user-models-production COMMAND howdy_user_models_test --production)
set_tests_properties(native-user-models-permissions native-user-models-production
                     PROPERTIES SKIP_RETURN_CODE 77)

howdy_add_native_test(
 howdy_user_model_codec_test
 native-user-model-codec
 user_model_codec_test.cpp
 user_model_codec_parsing_test.cpp
 user_model_codec_document_test.cpp
 user_model_codec_limits_test.cpp
)
target_link_libraries(
  howdy_user_model_codec_test PRIVATE
    howdy_storage PkgConfig::YYJSON howdy_base howdy_storage_readiness howdy_support
)

howdy_add_native_test(
 howdy_storage_fault_matrix_test
 native-storage-fault-matrix
 storage_fault_matrix_test.cpp
)
target_link_libraries(
  howdy_storage_fault_matrix_test PRIVATE
    howdy_storage_testing howdy_support_testing howdy_base howdy_storage howdy_storage_readiness
    howdy_support
)

foreach(target IN ITEMS howdy_user_model_codec_test howdy_storage_fault_matrix_test)
  target_include_directories(${target} PRIVATE ../src)
endforeach()
