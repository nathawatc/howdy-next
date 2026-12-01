howdy_add_native_test(
 howdy_config_entry_points_test
 native-config-entry-points
 config_entry_points_test.cpp
)
target_link_libraries(
 howdy_config_entry_points_test
 PRIVATE howdy_runtime_config_loader howdy_runtime_descriptors howdy_user_models
         howdy_config_file_testing
)

howdy_add_native_test(howdy_runtime_file_capabilities_test native-runtime-file-capabilities
                      runtime_file_capabilities_test.cpp)
target_link_libraries(howdy_runtime_file_capabilities_test
                      PRIVATE howdy_config_file_testing
                              howdy_storage_readiness howdy_support_testing)
