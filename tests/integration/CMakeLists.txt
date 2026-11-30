set(howdy_integration_dir "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration")
add_test(NAME native-howdy-help COMMAND howdy --help)
add_test(NAME native-howdy-version COMMAND howdy version)
howdy_assert_binary_result_nonroot(native-howdy-nonroot-path howdy 1
 "This command requires root privileges.\nRun it again with sudo.\n" ""
 -U coverage-user list)
add_test(NAME native-howdy-empty COMMAND howdy)
add_executable(howdy_bash_completion_integration_test
               tests/integration/bash_completion_test.cpp)
howdy_configure_native_test_target(howdy_bash_completion_integration_test)
add_test(
 NAME native-howdy-bash-completion
 COMMAND
  howdy_bash_completion_integration_test
  "${howdy_integration_dir}/bash_completion_test.sh"
  "$<TARGET_FILE:howdy>"
  "${CMAKE_CURRENT_SOURCE_DIR}/completions/howdy"
  ${howdy_test_emulator}
)

if(HOWDY_INSTALL_AUTH_HELPER_SETUID)
  set(howdy_auth_helper_install_mode 4755)
else()
  set(howdy_auth_helper_install_mode 755)
endif()

add_executable(howdy_install_layout_integration_test
               tests/integration/install_layout_test.cpp)
howdy_configure_native_test_target(howdy_install_layout_integration_test)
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
add_test(
 NAME native-howdy-privileged-install-paths
 COMMAND
  "${CMAKE_COMMAND}"
  -P "${PROJECT_SOURCE_DIR}/tests/cmake/privileged_install_paths_test.cmake"
)
add_test(
 NAME native-howdy-install-config
 COMMAND
  "${CMAKE_COMMAND}"
  "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
  -P "${PROJECT_SOURCE_DIR}/tests/cmake/install_config_test.cmake"
)
add_executable(howdy_install_preflight_integration_test
               tests/integration/install_preflight_test.cpp)
howdy_configure_native_test_target(howdy_install_preflight_integration_test)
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
              tests/integration/docs_generator_test.cpp)
howdy_configure_native_test_target(howdy_docs_generator_integration_test)
add_test(
 NAME native-howdy-docs-generator
 COMMAND
  howdy_docs_generator_integration_test
  "$<TARGET_FILE:howdy_docs_generator>"
  "${PROJECT_BINARY_DIR}/docs-generator-test"
  ${howdy_test_emulator}
)
add_executable(howdy_docs_integration_test tests/integration/docs_test.cpp)
howdy_configure_native_test_target(howdy_docs_integration_test)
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

foreach(binary IN ITEMS howdy howdy_compare howdy_auth_helper)
  get_target_property(binary_name ${binary} OUTPUT_NAME)
  if(NOT binary_name)
    set(binary_name ${binary})
  endif()
  string(REPLACE "_" "-" test_stem "${binary}")
  howdy_add_golden_test(
    native-${test_stem}-needed-libraries
    GOLDEN "tests/golden/needed-${binary_name}.txt"
    SCRIPT "${PROJECT_SOURCE_DIR}/cmake/golden/needed_libraries.cmake"
    DEFINES "READELF=${CMAKE_READELF}" "BINARY=$<TARGET_FILE:${binary}>"
  )
endforeach()

if(NOT CMAKE_CROSSCOMPILING)
  add_test(
    NAME native-howdy-golden-check
    COMMAND
      "${CMAKE_COMMAND}"
      "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/golden-check-test"
      -P "${PROJECT_SOURCE_DIR}/tests/cmake/golden_check_test.cmake"
  )
  add_test(
    NAME native-howdy-verify
    COMMAND
      "${CMAKE_COMMAND}" "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/verify-test"
      -P "${PROJECT_SOURCE_DIR}/tests/cmake/verify_test.cmake"
  )
  add_test(
    NAME native-howdy-module-boundaries
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
            -P "${PROJECT_SOURCE_DIR}/cmake/module_boundaries.cmake"
  )
  add_test(
    NAME native-howdy-invariant-registry
    COMMAND
      "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DCTEST=${CMAKE_CTEST_COMMAND}" "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
      -P "${PROJECT_SOURCE_DIR}/cmake/invariant_registry.cmake"
  )
  foreach(checker IN ITEMS module_boundaries invariant_registry)
    string(REPLACE "_" "-" checker_name "${checker}")
    add_test(
      NAME native-howdy-${checker_name}-rules
      COMMAND
        "${CMAKE_COMMAND}" "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/${checker}-rules-test" "-DCHECKER=${checker}"
        -P "${PROJECT_SOURCE_DIR}/tests/cmake/repository_rules_test.cmake"
    )
  endforeach()
  add_test(
    NAME native-howdy-link-closure
    COMMAND
      "${CMAKE_COMMAND}"
      "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/link-closure-test"
      "-DHOWDY_CMAKE_GENERATOR=${CMAKE_GENERATOR}"
      -P "${PROJECT_SOURCE_DIR}/tests/cmake/link_closure_test.cmake"
  )

  set(howdy_licenses_dir "${HOWDY_LICENSES_INSTALL_DIR}")
  cmake_path(ABSOLUTE_PATH howdy_licenses_dir BASE_DIRECTORY "${CMAKE_INSTALL_PREFIX}" NORMALIZE)
  find_program(HOWDY_FIND_PROGRAM find REQUIRED)
  howdy_add_golden_test(
    native-howdy-install-tree
    GOLDEN "${PROJECT_SOURCE_DIR}/tests/golden/install_tree.txt"
    SCRIPT "${PROJECT_SOURCE_DIR}/cmake/golden/install_tree.cmake"
    DEFINES
      "BUILD_DIR=${PROJECT_BINARY_DIR}"
      "STAGE_DIR=${PROJECT_BINARY_DIR}/install-tree-test"
      "DESTINATIONS=${PROJECT_BINARY_DIR}/install_destinations-$<CONFIG>.txt"
      "FIND=${HOWDY_FIND_PROGRAM}"
      "AUTH_HELPER_FILE=${HOWDY_HELPER_DIR}/$<TARGET_FILE_NAME:howdy_auth_helper>"
      "AUTH_HELPER_MODE=${howdy_auth_helper_install_mode}"
      "HOWDY_PAM_DIR=${HOWDY_PAM_DIR}"
      "HOWDY_HELPER_DIR=${HOWDY_HELPER_DIR}"
      "HOWDY_USER_MODELS_DIR=${HOWDY_USER_MODELS_DIR}"
      "HOWDY_MODELS_DIR=${HOWDY_MODELS_DIR}"
      "HOWDY_CONFIG_DIR=${HOWDY_CONFIG_DIR}"
      "HOWDY_LICENSES_DIR=${howdy_licenses_dir}"
      "CMAKE_INSTALL_FULL_MANDIR=${CMAKE_INSTALL_FULL_MANDIR}"
      "CMAKE_INSTALL_FULL_LOCALEDIR=${CMAKE_INSTALL_FULL_LOCALEDIR}"
      "CMAKE_INSTALL_FULL_DATADIR=${CMAKE_INSTALL_FULL_DATADIR}"
      "CMAKE_INSTALL_FULL_BINDIR=${CMAKE_INSTALL_FULL_BINDIR}"
      "CMAKE_INSTALL_PREFIX=${CMAKE_INSTALL_PREFIX}"
  )
  # Several staged installs of the instrumented tree take over two minutes, past any useful timeout.
  set_property(TEST native-howdy-install-layout APPEND PROPERTY LABELS no-sanitizer)
  # Both install from this build tree and rewrite its install_manifest.txt.
  set_tests_properties(
    native-howdy-install-layout native-howdy-install-tree
    PROPERTIES RESOURCE_LOCK howdy-build-tree-install
  )
  # The baseline is a native, non-privileged build; privileged builds only add tests.
  howdy_add_golden_test(
    native-howdy-ctest-inventory
    SUPERSET
    GOLDEN "${PROJECT_SOURCE_DIR}/tests/golden/ctest_inventory.txt"
    SCRIPT "${PROJECT_SOURCE_DIR}/cmake/golden/ctest_inventory.cmake"
    DEFINES "CTEST=${CMAKE_CTEST_COMMAND}" "BUILD_DIR=${PROJECT_BINARY_DIR}"
  )
endif()
