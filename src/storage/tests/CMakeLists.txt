howdy_add_native_test(
 howdy_user_models_test
 native-user-models
 user_models_test.cpp
 user_models_fd_load_test.cpp
 user_models_mutation_test.cpp
 user_models_failure_test.cpp
 user_models_verified_ops_test.cpp
)
target_link_libraries(howdy_user_models_test PRIVATE howdy_storage howdy_storage_testing)

howdy_add_native_test(
 howdy_user_model_codec_test
 native-user-model-codec
 user_model_codec_test.cpp
 user_model_codec_parsing_test.cpp
 user_model_codec_document_test.cpp
 user_model_codec_limits_test.cpp
)
target_link_libraries(
 howdy_user_model_codec_test PRIVATE howdy_storage PkgConfig::YYJSON
)

add_executable(howdy_storage_fault_matrix_test storage_fault_matrix_test.cpp)
howdy_configure_native_test_target(howdy_storage_fault_matrix_test)
target_link_libraries(howdy_storage_fault_matrix_test PRIVATE howdy_storage_testing
                      howdy_support_testing)
add_test(NAME native-storage-fault-matrix
         COMMAND howdy_storage_fault_matrix_test
           "${CMAKE_CURRENT_SOURCE_DIR}/fault_matrix.tsv"
           "${PROJECT_BINARY_DIR}/state-coverage/storage_transaction.txt")
set_tests_properties(native-storage-fault-matrix PROPERTIES FIXTURES_SETUP howdy_storage_trace)
add_test(
  NAME native-howdy-state-coverage
  COMMAND "${CMAKE_COMMAND}" "-DTRACE_DIR=${PROJECT_BINARY_DIR}/state-coverage"
          "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}" -P "${PROJECT_SOURCE_DIR}/cmake/state_coverage.cmake"
)
set_tests_properties(native-howdy-state-coverage PROPERTIES
                     FIXTURES_REQUIRED "howdy_config_trace;howdy_storage_trace")
howdy_add_golden_test(native-storage-transaction-state-diagram GOLDEN golden/transaction_states.mmd
                     COMMAND "$<TARGET_FILE:howdy_storage_fault_matrix_test>")
