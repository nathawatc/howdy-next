add_test(NAME native-auth-helper-help COMMAND howdy_auth_helper --help)
set(auth_helper_usage
 "Usage: $<TARGET_FILE:howdy_auth_helper> open <user>\n")
howdy_assert_binary_result(native-auth-helper-empty howdy_auth_helper 1
 "${auth_helper_usage}" "")
howdy_assert_binary_result(
 native-auth-helper-unknown-command howdy_auth_helper 1
 "${auth_helper_usage}" "" unknown alice)
howdy_assert_binary_result_nonroot(
 native-auth-helper-open-guard howdy_auth_helper 1 ""
 "howdy-auth-helper must be installed setuid root\n" open ../alice)
howdy_add_native_test(
 howdy_auth_helper_test
 native-auth-helper
 auth_helper_test.cpp
 auth_helper_diagnostics_test.cpp
 auth_helper_descriptors_test.cpp
)
target_link_libraries(
  howdy_auth_helper_test PRIVATE
    howdy_auth_helper_core howdy_config_file_testing howdy_runtime_descriptors howdy_protocol
    howdy_base howdy_config_file howdy_storage_readiness howdy_support
)
target_include_directories(howdy_auth_helper_test PRIVATE ../src)

add_executable(howdy_auth_helper_request_diagram request_diagram.cpp)
howdy_configure_test_target(howdy_auth_helper_request_diagram)
target_include_directories(howdy_auth_helper_request_diagram PRIVATE ../src)
target_link_libraries(howdy_auth_helper_request_diagram PRIVATE howdy_base)
howdy_add_golden_test(
  native-auth-helper-request-diagram GOLDEN golden/auth_helper_request.mmd
  COMMAND ${howdy_test_emulator} "$<TARGET_FILE:howdy_auth_helper_request_diagram>"
)
