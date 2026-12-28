# Script tests for the build, install, and repository tooling.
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

if(NOT CMAKE_CROSSCOMPILING)
  add_test(
  NAME native-test-timeout-defaults
  COMMAND
   "${CMAKE_COMMAND}"
   "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
   "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/timeout-defaults-test"
   "-DHOWDY_CMAKE_GENERATOR=${CMAKE_GENERATOR}"
   -P "${PROJECT_SOURCE_DIR}/tests/cmake/timeout_defaults_test.cmake"
 )
  add_executable(howdy_test_outcome_probe test_outcome_probe.cpp)
  howdy_configure_test_target(howdy_test_outcome_probe)
  add_dependencies(howdy_test_outcome_probe howdy_docs_integration_test)
  add_test(NAME native-test-outcomes COMMAND "${CMAKE_COMMAND}"
    "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/test-outcomes"
    "-DPROBE=$<TARGET_FILE:howdy_test_outcome_probe>"
    "-DDOCS_TEST=$<TARGET_FILE:howdy_docs_integration_test>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/test_outcomes_test.cmake")
  if(NOT HOWDY_GIT_EXECUTABLE STREQUAL "")
    add_test(
     NAME native-tidy-incremental
     COMMAND
      "${CMAKE_COMMAND}"
      "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/tidy-incremental-test"
      "-DHOWDY_GIT_EXECUTABLE=${HOWDY_GIT_EXECUTABLE}"
      -P "${PROJECT_SOURCE_DIR}/tests/cmake/tidy_incremental_test.cmake"
    )
  else()
    # Report this test as skipped on builds without git.
    add_test(NAME native-tidy-incremental COMMAND sh -c "echo 'SKIP: git unavailable' && exit 77")
    set_tests_properties(native-tidy-incremental PROPERTIES SKIP_RETURN_CODE 77)
  endif()
  add_test(
   NAME native-fuzzing-option
   COMMAND
    "${CMAKE_COMMAND}"
    -P "${PROJECT_SOURCE_DIR}/tests/cmake/fuzzing_option_test.cmake"
  )
  add_test(
    NAME native-emulator-isolation
    COMMAND "${CMAKE_COMMAND}"
      "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/native-emulator-test"
      -P "${PROJECT_SOURCE_DIR}/tests/cmake/native_emulator_test.cmake"
  )
endif()

if(NOT CMAKE_CROSSCOMPILING)
  string(JOIN "|" howdy_guard_include_dirs
    "$<TARGET_PROPERTY:howdy_config_defaults,INTERFACE_INCLUDE_DIRECTORIES>"
    "$<TARGET_PROPERTY:howdy_config,INTERFACE_INCLUDE_DIRECTORIES>"
    "$<TARGET_PROPERTY:howdy_config_schema,INTERFACE_INCLUDE_DIRECTORIES>"
    "$<TARGET_PROPERTY:howdy_config_file,INTERFACE_INCLUDE_DIRECTORIES>"
    "$<TARGET_PROPERTY:howdy_support,INTERFACE_INCLUDE_DIRECTORIES>"
    "$<TARGET_PROPERTY:howdy_base,INTERFACE_INCLUDE_DIRECTORIES>")
  add_test(
    NAME native-pam-explicit-config-guard
    COMMAND
      "${CMAKE_COMMAND}" "-DCOMPILER=${CMAKE_CXX_COMPILER}"
      "-DINCLUDE_DIRS=${howdy_guard_include_dirs}"
      "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/explicit-config-guard-test"
      -P "${PROJECT_SOURCE_DIR}/tests/cmake/explicit_config_guard_test.cmake"
  )
endif()

# Host-only architecture and configuration checks: safe to register during cross-compilation.
add_test(
  NAME native-howdy-module-boundaries
  COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
          "-DMODULE_GRAPH=${PROJECT_BINARY_DIR}/module_graph.json"
          -P "${PROJECT_SOURCE_DIR}/cmake/module_boundaries.cmake"
)
add_test(
  NAME native-howdy-module-boundaries-rules
  COMMAND
    "${CMAKE_COMMAND}" "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/module_boundaries-rules-test"
    "-DCHECKER=module_boundaries"
    -P "${PROJECT_SOURCE_DIR}/tests/cmake/repository_rules_test.cmake"
)
add_test(
  NAME native-howdy-module-rules
  COMMAND
    "${CMAKE_COMMAND}" "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/module-rules-test"
    "-DHOWDY_CMAKE_GENERATOR=${CMAKE_GENERATOR}"
    -P "${PROJECT_SOURCE_DIR}/tests/cmake/module_rules_test.cmake"
)
add_test(
  NAME native-howdy-link-closure
  COMMAND
    "${CMAKE_COMMAND}"
    "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/link-closure-test"
    "-DHOWDY_CMAKE_GENERATOR=${CMAKE_GENERATOR}"
    -P "${PROJECT_SOURCE_DIR}/tests/cmake/link_closure_test.cmake"
)

add_test(
  NAME native-cross-pkg-config-isolation
  COMMAND "${CMAKE_COMMAND}"
    "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/cross-pkg-config-test"
    "-DHOWDY_CMAKE_GENERATOR=${CMAKE_GENERATOR}"
    -P "${PROJECT_SOURCE_DIR}/tests/cmake/pkg_config_isolation_test.cmake"
)
add_test(
  NAME native-config-cross-compilation
  COMMAND
   "${CMAKE_COMMAND}"
   "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
   "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/config-cross-compilation-test"
   "-DHOWDY_CMAKE_GENERATOR=${CMAKE_GENERATOR}"
   "-DHOWDY_CONFIG_GENERATOR=$<TARGET_FILE:howdy_config_generator>"
   "-DHOWDY_TEST_EMULATOR=${howdy_test_emulator}"
   "-DHOWDY_PACKAGED_CONFIG_SCRIPT=${HOWDY_PACKAGED_CONFIG_SCRIPT}"
   -P "${PROJECT_SOURCE_DIR}/tests/cmake/config_generation_test.cmake"
)
set_tests_properties(
  native-config-cross-compilation
  PROPERTIES
   TIMEOUT 120
)
function(add_version_test test git_executable)
  add_test(NAME ${test} COMMAND "${CMAKE_COMMAND}"
      "-DHOWDY_VERSION_GENERATOR=${HOWDY_VERSION_GENERATOR}"
      "-DHOWDY_VERSION_TEMPLATE=${HOWDY_VERSION_TEMPLATE}"
      "-DHOWDY_PROJECT_VERSION=${PROJECT_VERSION}"
      "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DHOWDY_TEST_ROOT=${PROJECT_BINARY_DIR}/${test}"
      "-DHOWDY_GIT_EXECUTABLE=${git_executable}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/version_metadata_test.cmake")
  set_tests_properties(${test} PROPERTIES TIMEOUT 60)
endfunction()
add_version_test(native-version-metadata "")
if(HOWDY_GIT_EXECUTABLE STREQUAL "")
  add_test(NAME native-version-metadata-git COMMAND sh -c "echo 'SKIP: git unavailable' && exit 77")
  set_tests_properties(native-version-metadata-git PROPERTIES SKIP_RETURN_CODE 77)
else()
  add_version_test(native-version-metadata-git "${HOWDY_GIT_EXECUTABLE}")
endif()
