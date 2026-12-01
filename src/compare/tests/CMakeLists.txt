add_test(NAME native-compare-help COMMAND howdy_compare --help)
set_property(
 TEST native-compare-help
 PROPERTY
  ENVIRONMENT_MODIFICATION
  "HOWDY_COMPARE_VERDICT_FD=unset:"
  "HOWDY_COMPARE_CONFIG_FD=unset:"
  "HOWDY_COMPARE_MODEL_FD=unset:"
)
howdy_assert_binary_result(native-compare-unknown-arg howdy_compare 12 ""
 "Unknown argument: --unknown\n" --unknown)
howdy_assert_binary_result(native-compare-pam-help-user howdy_compare 12 ""
 "Unknown argument: --help\n" --help)
set_tests_properties(
 native-compare-pam-help-user
 PROPERTIES ENVIRONMENT "HOWDY_COMPARE_VERDICT_FD=3"
)
howdy_assert_binary_result(native-compare-trailing-help howdy_compare 12 ""
 "Unknown argument: --help\n" alice --help)
howdy_assert_binary_result(native-compare-missing-user howdy_compare 12 "" "")
howdy_add_native_test(
 howdy_compare_entrypoint_test
 native-compare-no-model
 compare_entrypoint_test.cpp
)
set(
 compare_no_model_root
 "${CMAKE_CURRENT_BINARY_DIR}/compare-no-model-test"
)
target_compile_definitions(
 howdy_compare_entrypoint_test
 PRIVATE
  "HOWDY_PACKAGED_CONFIG_PATH=\"${HOWDY_PACKAGED_CONFIG_PATH}\""
  "HOWDY_COMPARE_NO_MODEL_ROOT=\"${compare_no_model_root}\""
)
target_link_libraries(howdy_compare_entrypoint_test PRIVATE
                      howdy_compare_core howdy_opencv
  howdy_base howdy_compare_privileges howdy_compare_privileges_testing howdy_compare_sandbox
  howdy_compare_sandbox_testing howdy_config_schema howdy_model_assets howdy_protocol
  howdy_support howdy_vision
)
add_dependencies(howdy_compare_entrypoint_test howdy_packaged_config)

set(compare_success_root "${CMAKE_CURRENT_BINARY_DIR}/compare-success-test")
set(compare_state_trace "${PROJECT_BINARY_DIR}/state-coverage/compare_hardening.txt")
howdy_add_native_test(
 howdy_compare_entrypoint_success_test
 native-compare-entrypoint-success
 compare_entrypoint_success_test.cpp
)
target_compile_definitions(
 howdy_compare_entrypoint_success_test
 PRIVATE
  "HOWDY_PACKAGED_CONFIG_PATH=\"${HOWDY_PACKAGED_CONFIG_PATH}\""
  "HOWDY_COMPARE_STATE_TRACE_PATH=\"${compare_state_trace}\""
  "HOWDY_COMPARE_SUCCESS_ROOT=\"${compare_success_root}\""
)
target_link_libraries(howdy_compare_entrypoint_success_test PRIVATE
                      howdy_compare_core howdy_opencv
  howdy_base howdy_compare_privileges howdy_compare_privileges_testing howdy_compare_sandbox
  howdy_compare_sandbox_testing howdy_config_schema howdy_model_assets howdy_protocol
  howdy_support howdy_vision
)
add_dependencies(howdy_compare_entrypoint_success_test howdy_packaged_config)
# The entrypoint applies the 2.5 GiB address-space limit in this process. Pin the same threads the
# PAM module passes to compare so an OpenMP-built OpenBLAS does not reserve the limit at load.
set_tests_properties(
 native-compare-entrypoint-success
 PROPERTIES
  ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1"
  FIXTURES_SETUP howdy_compare_trace
)

howdy_add_native_test(
 howdy_compare_args_test
 native-compare-args
 compare_args_test.cpp
)
target_link_libraries(howdy_compare_args_test PRIVATE howdy_compare_core
  howdy_base howdy_protocol howdy_support
)

howdy_add_native_test(
 howdy_compare_logic_test
 native-compare-logic
 compare_logic_test.cpp
)
target_link_libraries(
  howdy_compare_logic_test PRIVATE
    howdy_compare_core howdy_opencv howdy_protocol howdy_support
)

howdy_add_native_test(
 howdy_compare_engine_test
 native-compare-engine
 compare_engine_test.cpp
 compare_engine_frame_test.cpp
 compare_engine_inference_test.cpp
)
target_link_libraries(
  howdy_compare_engine_test PRIVATE
    howdy_compare_core howdy_opencv howdy_base howdy_compare_privileges
    howdy_compare_privileges_testing howdy_config_schema howdy_support howdy_vision
)

howdy_add_native_test(
 howdy_compare_capture_session_test
 native-compare-capture-session
 compare_capture_session_test.cpp
)
target_link_libraries(
  howdy_compare_capture_session_test PRIVATE
    howdy_compare_core howdy_config_schema howdy_support howdy_vision
)

howdy_add_native_test(
 howdy_compare_processing_test
 native-compare-processing
 compare_processing_test.cpp
)
target_link_libraries(
  howdy_compare_processing_test PRIVATE
    howdy_compare_core howdy_base howdy_compare_privileges howdy_compare_privileges_testing
    howdy_compare_sandbox howdy_compare_sandbox_testing howdy_config_schema howdy_protocol
    howdy_support howdy_vision
)

# ASan reserves far more address space than the sandbox's RLIMIT_AS allows and slows compare past
# its RLIMIT_CPU, so tests that apply the real limits or filter run only uninstrumented.
set_property(
  TEST native-compare-no-model
       native-compare-entrypoint-success
  APPEND PROPERTY LABELS no-sanitizer
)

foreach(compare_test IN ITEMS howdy_compare_entrypoint_test howdy_compare_entrypoint_success_test
                             howdy_compare_args_test howdy_compare_logic_test
                             howdy_compare_engine_test howdy_compare_capture_session_test
                             howdy_compare_processing_test)
  target_include_directories(${compare_test} PRIVATE ../src)
  target_link_libraries(${compare_test} PRIVATE howdy_vision howdy_protocol howdy_opencv
                            howdy_support howdy_model_assets howdy_compare_privileges_testing
                            howdy_compare_sandbox_testing)
endforeach()

add_executable(howdy_compare_hardening_diagram hardening_diagram.cpp)
howdy_configure_test_target(howdy_compare_hardening_diagram)
target_include_directories(howdy_compare_hardening_diagram PRIVATE ../src)
target_link_libraries(howdy_compare_hardening_diagram PRIVATE howdy_base)
howdy_add_golden_test(
  native-compare-hardening-diagram GOLDEN golden/compare_hardening.mmd
  COMMAND ${howdy_test_emulator} "$<TARGET_FILE:howdy_compare_hardening_diagram>"
)
