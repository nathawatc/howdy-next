function(howdy_add_cli_test target test_name)
  howdy_add_native_test(${target} ${test_name} ${ARGN})
  target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
endfunction()

howdy_add_cli_test(
 howdy_clear_cli_test
 native-clear-cli
 clear_cli_test.cpp
)
target_link_libraries(howdy_clear_cli_test PRIVATE howdy_cli
  howdy_command_catalog howdy_storage howdy_storage_readiness howdy_support
)

howdy_add_cli_test(
 howdy_config_cli_test
 native-config-cli
 config_cli_test.cpp
 config_cli_workflow_test.cpp
 config_cli_integration_test.cpp
)
target_link_options(howdy_config_cli_test PRIVATE "LINKER:--wrap=initgroups")
target_link_libraries(
  howdy_config_cli_test PRIVATE
    howdy_cli howdy_config_file_testing howdy_support_testing howdy_command_catalog
    howdy_config_schema howdy_support
)

howdy_add_cli_test(
 howdy_disable_cli_test
 native-disable-cli
 disable_cli_test.cpp
)
target_link_libraries(howdy_disable_cli_test PRIVATE howdy_cli
  howdy_command_catalog howdy_config howdy_config_schema howdy_support howdy_runtime_paths
)

howdy_add_cli_test(
 howdy_set_cli_test
 native-set-cli
 set_cli_test.cpp
)
target_link_libraries(howdy_set_cli_test PRIVATE howdy_cli
  howdy_command_catalog howdy_config howdy_support howdy_runtime_paths
)

howdy_add_cli_test(
 howdy_list_cli_test
 native-list-cli
 list_cli_test.cpp
)
target_link_libraries(howdy_list_cli_test PRIVATE howdy_cli
  howdy_command_catalog howdy_storage howdy_storage_readiness howdy_support
)

howdy_add_cli_test(
 howdy_add_cli_test
 native-add-cli
 add_cli_test.cpp
 add_cli_preflight_test.cpp
 add_cli_capture_test.cpp
 add_cli_arguments_test.cpp
)
target_link_libraries(howdy_add_cli_test PRIVATE howdy_cli howdy_opencv
  howdy_base howdy_command_catalog howdy_config howdy_config_schema
  howdy_storage_readiness howdy_support howdy_vision
)

howdy_add_cli_test(
 howdy_enrollment_capture_test
 native-enrollment-capture
 enrollment_capture_test.cpp
)
target_link_libraries(
  howdy_enrollment_capture_test PRIVATE
    howdy_vision howdy_opencv howdy_base howdy_config_schema howdy_support
)

howdy_add_cli_test(
 howdy_remove_cli_test
 native-remove-cli
 remove_cli_test.cpp
)
target_link_libraries(howdy_remove_cli_test PRIVATE howdy_cli
  howdy_base howdy_command_catalog howdy_storage howdy_storage_readiness howdy_support
)

howdy_add_cli_test(
 howdy_test_cli_test
 native-test-cli
 test_cli_test.cpp
)
target_link_libraries(howdy_test_cli_test PRIVATE howdy_cli howdy_opencv
  howdy_command_catalog howdy_config howdy_config_schema
  howdy_storage_readiness howdy_support howdy_vision
)

howdy_add_cli_test(
 howdy_test_gui_probe_test
 native-test-gui-probe
 test_gui_probe_test.cpp
)
target_link_libraries(howdy_test_gui_probe_test PRIVATE howdy_cli howdy_support_testing
  howdy_support
)

howdy_add_cli_test(
 howdy_privilege_drop_test
 native-privilege-drop
 privilege_drop_test.cpp
)
target_link_libraries(howdy_privilege_drop_test PRIVATE howdy_cli howdy_support_testing
  howdy_support
)

howdy_add_cli_test(
 howdy_test_preview_session_test
 native-test-preview-session
 test_preview_session_test.cpp
 test_preview_renderer_test.cpp
)
target_link_libraries(
  howdy_test_preview_session_test PRIVATE
    howdy_cli howdy_vision howdy_opencv howdy_command_catalog howdy_config howdy_config_schema
    howdy_storage_readiness howdy_support
)

howdy_add_cli_test(
 howdy_snapshot_cli_test
 native-snapshot-cli
 snapshot_cli_test.cpp
)
target_link_libraries(howdy_snapshot_cli_test PRIVATE howdy_cli howdy_opencv
  howdy_command_catalog howdy_config howdy_config_schema howdy_support
)

howdy_add_cli_test(
 howdy_snapshot_writer_test
 native-snapshot-writer
 snapshot_writer_test.cpp
 snapshot_writer_security_test.cpp
)
target_link_libraries(
  howdy_snapshot_writer_test PRIVATE
    howdy_cli howdy_opencv howdy_base howdy_command_catalog howdy_config howdy_support
)

howdy_add_cli_test(
 howdy_download_models_test
 native-download-models
 download_models_test.cpp
 download_models_entrypoint_test.cpp
 download_models_integrity_test.cpp
 download_models_manifest_test.cpp
 download_models_proxy_test.cpp
 download_models_test_support.cpp
)
target_link_libraries(
  howdy_download_models_test PRIVATE
    howdy_cli PkgConfig::LIBCURL Threads::Threads howdy_base howdy_command_catalog
    howdy_model_assets howdy_support
)

howdy_add_cli_test(
 howdy_production_bindings_test
 native-howdy-production-bindings
 command_table_test.cpp
)
# Composes app with the production table, as bin/howdy does.
target_link_libraries(howdy_production_bindings_test PRIVATE howdy_cli howdy_app
  howdy_command_catalog howdy_support
)
