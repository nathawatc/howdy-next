cmake_minimum_required(VERSION 3.31)

project(howdy_cross_compilation_fixture LANGUAGES NONE)

if(NOT DEFINED HOWDY_SOURCE_DIR OR "${HOWDY_SOURCE_DIR}" STREQUAL "")
  message(FATAL_ERROR "HOWDY_SOURCE_DIR is required")
endif()
include("${HOWDY_SOURCE_DIR}/cmake/howdy_cross_compilation.cmake")

if(NOT CMAKE_CROSSCOMPILING)
  message(FATAL_ERROR "Fixture did not enter cross-compiling mode")
endif()
add_executable(howdy_config_generator IMPORTED)
set_target_properties(
  howdy_config_generator
  PROPERTIES IMPORTED_LOCATION "${CMAKE_CROSSCOMPILING_EMULATOR}"
)
get_target_property(
 fixture_emulator
 howdy_config_generator
 CROSSCOMPILING_EMULATOR
)
if(NOT fixture_emulator STREQUAL CMAKE_CROSSCOMPILING_EMULATOR)
  message(
  FATAL_ERROR
  "Fixture emulator property mismatch: ${fixture_emulator}"
 )
endif()

# Verify that host-only architecture checks are registered during cross-compilation while
# native-only compiler/host-execution checks remain gated out.
enable_testing()
set(PROJECT_SOURCE_DIR "${HOWDY_SOURCE_DIR}")
set(HOWDY_GIT_EXECUTABLE "")
set(HOWDY_PACKAGED_CONFIG_SCRIPT "${HOWDY_SOURCE_DIR}/cmake/packaged_config.cmake")
set(HOWDY_VERSION_GENERATOR "${HOWDY_SOURCE_DIR}/cmake/generate_version.cmake")
set(HOWDY_VERSION_TEMPLATE "${HOWDY_SOURCE_DIR}/src/version/src/version.cpp.in")
set(PROJECT_VERSION "0.0.0")
set(howdy_test_emulator "${CMAKE_CROSSCOMPILING_EMULATOR}")
include("${HOWDY_SOURCE_DIR}/tests/cmake/CMakeLists.txt")

get_property(registered_tests DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY TESTS)
foreach(expected_test IN ITEMS native-howdy-module-boundaries
                               native-howdy-module-boundaries-rules
                               native-howdy-module-rules
                               native-howdy-link-closure)
  if(NOT expected_test IN_LIST registered_tests)
    message(FATAL_ERROR "Cross build did not register architecture test '${expected_test}'")
  endif()
endforeach()
foreach(native_only_test IN ITEMS native-pam-explicit-config-guard
                                  native-test-timeout-defaults
                                  native-emulator-isolation)
  if(native_only_test IN_LIST registered_tests)
    message(
      FATAL_ERROR
      "Cross build unexpectedly registered native-only test '${native_only_test}'"
    )
  endif()
endforeach()
