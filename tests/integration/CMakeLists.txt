if(NOT CMAKE_CROSSCOMPILING)
  add_executable(howdy_nonroot_launcher nonroot_launcher.cpp)
  howdy_configure_test_target(howdy_nonroot_launcher)
endif()


set(howdy_integration_dir "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME native-ci-report
         COMMAND bash tests/integration/ci_report_test.sh bash ci/test.sh check
         WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
set_tests_properties(native-ci-report PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME native-ci-runner
         COMMAND bash tests/integration/ci_runner_test.sh
         WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
add_test(NAME native-howdy-help COMMAND howdy --help)
add_test(NAME native-howdy-version COMMAND howdy version)
howdy_assert_binary_result_nonroot(native-howdy-nonroot-path howdy 1
 "This command requires root privileges.\nRun it again with sudo.\n" ""
 -U coverage-user list)
add_test(NAME native-howdy-empty COMMAND howdy)
add_executable(howdy_bash_completion_integration_test
               bash_completion_test.cpp)
target_link_libraries(howdy_bash_completion_integration_test PRIVATE howdy_support)
howdy_configure_test_target(howdy_bash_completion_integration_test)
add_test(
 NAME native-howdy-bash-completion
 COMMAND
  howdy_bash_completion_integration_test
  "${howdy_integration_dir}/bash_completion_test.sh"
  "$<TARGET_FILE:howdy>"
  "${PROJECT_SOURCE_DIR}/completions/howdy"
  ${howdy_test_emulator}
)

if(HOWDY_INSTALL_AUTH_HELPER_SETUID)
  set(howdy_auth_helper_install_mode 4755)
else()
  set(howdy_auth_helper_install_mode 755)
endif()

add_executable(howdy_install_layout_integration_test
               install_layout_test.cpp)
target_link_libraries(howdy_install_layout_integration_test PRIVATE howdy_support)
howdy_configure_test_target(howdy_install_layout_integration_test)
add_test(
 NAME native-howdy-install-layout
 COMMAND
  howdy_install_layout_integration_test
  "${PROJECT_BINARY_DIR}"
  "${CMAKE_INSTALL_PREFIX}"
  "${CMAKE_INSTALL_BINDIR}"
  "${CMAKE_INSTALL_LIBEXECDIR}"
  "${CMAKE_INSTALL_DATADIR}"
  "${CMAKE_INSTALL_LOCALEDIR}"
  "${CMAKE_INSTALL_MANDIR}"
  "${HOWDY_HELPER_DIR}"
  "${HOWDY_PAM_DIR}"
  "${HOWDY_CONFIG_DIR}"
  "${HOWDY_CONFIG_PATH}"
  "${HOWDY_MODELS_DIR}"
  "${HOWDY_USER_MODELS_DIR}"
  "${HOWDY_LICENSES_INSTALL_DIR}"
  "${howdy_auth_helper_install_mode}"
)
add_executable(howdy_install_preflight_integration_test
               install_preflight_test.cpp)
target_link_libraries(howdy_install_preflight_integration_test PRIVATE howdy_support)
howdy_configure_test_target(howdy_install_preflight_integration_test)
add_dependencies(howdy_install_preflight_integration_test howdy_install_preflight)
add_test(
 NAME native-howdy-install-preflight
 COMMAND
  howdy_install_preflight_integration_test
  "$<TARGET_FILE:howdy_install_preflight>"
  "${PROJECT_BINARY_DIR}/install-preflight-test"
  ${howdy_test_emulator}
)
add_executable(howdy_docs_generator_integration_test
              docs_generator_test.cpp)
target_link_libraries(howdy_docs_generator_integration_test PRIVATE howdy_support)
howdy_configure_test_target(howdy_docs_generator_integration_test)
add_test(
 NAME native-howdy-docs-generator
 COMMAND
  howdy_docs_generator_integration_test
  "$<TARGET_FILE:howdy_docs_generator>"
  "${PROJECT_BINARY_DIR}/docs-generator-test"
  ${howdy_test_emulator}
)
add_executable(howdy_docs_integration_test docs_test.cpp)
target_link_libraries(howdy_docs_integration_test PRIVATE howdy_support)
howdy_configure_test_target(howdy_docs_integration_test)
add_test(NAME native-howdy-docs-render COMMAND howdy_docs_integration_test --render
  "${HOWDY_MAN1_PATH}" "${HOWDY_MAN5_PATH}" "${HOWDY_MAN8_PATH}")
set_tests_properties(native-howdy-docs-render PROPERTIES SKIP_RETURN_CODE 77)
add_test(
 NAME native-howdy-docs
 COMMAND
  howdy_docs_integration_test
  "${PROJECT_BINARY_DIR}"
  "${PROJECT_SOURCE_DIR}"
  "${HOWDY_MAN1_PATH}"
  "${HOWDY_MAN5_PATH}"
  "${HOWDY_MAN8_PATH}"
  "${HOWDY_CONFIG_DIR}"
  "${HOWDY_CONFIG_PATH}"
  "${HOWDY_MODELS_DIR}"
  "${HOWDY_USER_MODELS_DIR}"
  "${HOWDY_AUTH_HELPER_PATH}"
)


if(NOT CMAKE_CROSSCOMPILING)
  # Repeated staged installs of the instrumented tree exceed the test timeout.
  set_property(TEST native-howdy-install-layout APPEND PROPERTY LABELS no-sanitizer)
endif()
