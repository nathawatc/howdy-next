howdy_add_native_test(
 howdy_dispatch_test
 native-howdy-dispatch
 howdy_dispatch_test.cpp
 howdy_completion_test.cpp
)
target_link_libraries(
  howdy_dispatch_test PRIVATE
    howdy_app howdy_version howdy_config_schema howdy_support_testing howdy_command_catalog
    howdy_support
)

howdy_add_native_test(
 howdy_main_test
 native-howdy-main
 howdy_main_test.cpp
)
target_link_libraries(
  howdy_main_test PRIVATE
    howdy_app howdy_runtime_paths howdy_install_paths howdy_support
)

