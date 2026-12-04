howdy_add_native_test(
 howdy_runtime_paths_test
 native-runtime-paths
 runtime_paths_test.cpp
)
target_link_libraries(
  howdy_runtime_paths_test PRIVATE
    howdy_runtime_paths howdy_install_paths howdy_config_file howdy_support
)
