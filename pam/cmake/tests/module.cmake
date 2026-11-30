howdy_add_pam_test(
 pam_options_test
 pam-options
 tests/module/pam_options_test.cpp
)
target_link_libraries(pam_options_test PRIVATE pam_options)

howdy_add_pam_test(
 pam_entrypoint_test
 pam-entrypoint
 tests/module/entrypoint_test.cpp
)
target_link_libraries(pam_entrypoint_test PRIVATE pam_entrypoint)

howdy_add_pam_test(
 pam_status_mapping_test
 pam-status-mapping
 tests/module/status_mapping_test.cpp
)
target_link_libraries(pam_status_mapping_test PRIVATE pam_module)
target_compile_definitions(
 pam_status_mapping_test
 PRIVATE HOWDY_TEST_LOCALEDIR="${CMAKE_CURRENT_BINARY_DIR}/po"
)
add_dependencies(pam_status_mapping_test howdy-gmo)
set_tests_properties(pam-status-mapping PROPERTIES SKIP_RETURN_CODE 77)

howdy_add_pam_test(
 pam_confirmation_message_test
 pam-confirmation-message
 tests/module/confirmation_message_test.cpp
)
target_link_libraries(pam_confirmation_message_test PRIVATE pam_module)

howdy_add_pam_test(
 pam_auth_eligibility_test
 pam-auth-eligibility
 tests/module/auth_eligibility_test.cpp
)
target_link_libraries(pam_auth_eligibility_test PRIVATE pam_module)

howdy_add_pam_test(
 pam_abi_entrypoints_test
 pam-abi-entrypoints
 tests/module/abi_entrypoints_test.cpp
)
target_link_libraries(
 pam_abi_entrypoints_test
 PRIVATE pam_entrypoint pam_unsupported_entrypoints
)

howdy_add_pam_test(
 pam_auth_flow_helpers_test
 pam-auth-flow-helpers
 tests/module/auth_flow_helpers_test.cpp
 tests/module/auth_flow_integration_test.cpp
)
target_link_libraries(
 pam_auth_flow_helpers_test
 PRIVATE pam_entrypoint pam_module pam_production_entrypoint
         pam_explicit_config_path
)
# Lets auth-flow tests simulate module-context PAM_AUTHTOK items via pam_get_item.
target_link_options(
 pam_auth_flow_helpers_test
 PRIVATE "LINKER:--wrap=pam_get_item"
)

howdy_add_golden_test(
 pam-module-exports
 GOLDEN tests/golden/exports.txt
 SCRIPT cmake/tests/module_exports.cmake
 DEFINES "NM=${CMAKE_NM}" "MODULE=$<TARGET_FILE:pam_howdy>"
)
add_test(
 NAME pam-module-imports
 COMMAND
  "${CMAKE_COMMAND}"
  "-DNM=${CMAKE_NM}"
  "-DMODULE=$<TARGET_FILE:pam_howdy>"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/check_module_imports.cmake"
)
howdy_add_golden_test(
 pam-module-needed-libraries
 GOLDEN tests/golden/needed.txt
 SCRIPT "${PROJECT_SOURCE_DIR}/cmake/golden/needed_libraries.cmake"
 DEFINES "READELF=${CMAKE_READELF}" "BINARY=$<TARGET_FILE:pam_howdy>"
)
