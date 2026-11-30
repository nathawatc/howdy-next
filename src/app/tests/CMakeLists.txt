howdy_add_native_test(
 howdy_command_catalog_test
 native-command-catalog
 command_catalog_test.cpp
)
target_link_libraries(howdy_command_catalog_test PRIVATE howdy_command_catalog)

howdy_add_native_test(
 howdy_man_reference_test
 native-man-reference
 ${PROJECT_SOURCE_DIR}/src/docs/tests/man_reference_test.cpp
)
target_link_libraries(
 howdy_man_reference_test
 PRIVATE
  howdy_man_reference
  howdy_command_catalog
  howdy_pam_option_catalog
  howdy_config_schema
)

howdy_add_native_test(
 howdy_dispatch_test
 native-howdy-dispatch
 howdy_dispatch_test.cpp
 howdy_completion_test.cpp
)
target_link_libraries(howdy_dispatch_test PRIVATE howdy_cli_core howdy_version)

howdy_add_native_test(
 howdy_main_test
 native-howdy-main
 howdy_main_test.cpp
)
target_link_libraries(howdy_main_test PRIVATE howdy_cli_core howdy_runtime_paths howdy_install_paths)

howdy_add_native_test(
 howdy_production_bindings_test
 native-howdy-production-bindings
 howdy_production_bindings_test.cpp
)
target_link_libraries(howdy_production_bindings_test PRIVATE howdy_cli)
