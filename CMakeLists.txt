cmake_minimum_required(VERSION 3.31)

project(
 howdy
 VERSION 3.5.0
 DESCRIPTION "Modern C++ facial authentication on Linux"
 HOMEPAGE_URL "https://github.com/nathawatc/howdy-next"
 LANGUAGES CXX
)

include(cmake/howdy_cross_compilation.cmake)
include(cmake/howdy_fuzzing.cmake)
include(cmake/howdy_golden.cmake)
include(cmake/howdy_link_closure.cmake)
include(cmake/howdy_sanitizers.cmake)
include(cmake/howdy_privileged_test_paths.cmake)
include(cmake/howdy_test_timeouts.cmake)

string(TIMESTAMP HOWDY_MAN_DATE "%Y-%m-%d" UTC)
if(HOWDY_MAN_DATE STREQUAL "")
  message(FATAL_ERROR "Cannot determine UTC documentation date")
endif()

howdy_require_crosscompiling_emulator()

if(NOT CMAKE_CONFIGURATION_TYPES AND CMAKE_BUILD_TYPE STREQUAL "")
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

include(GNUInstallDirs)
include(cmake/howdy_install.cmake)
include(CTest)
include(CheckPIESupported)
include(CheckCXXSourceCompiles)
include(CMakePushCheckState)
find_package(PkgConfig REQUIRED)
include(cmake/howdy_pkg_config.cmake)
set(howdy_pkg_config_prefixes OPENCV5 INIREADER YYJSON LIBCURL OPENSSL LIBEVDEV)
howdy_isolate_cross_pkg_config(${howdy_pkg_config_prefixes})
find_package(Threads REQUIRED)
find_package(Git QUIET)

if(NOT DEFINED HOWDY_GIT_COMMIT)
  set(
  HOWDY_GIT_COMMIT
  ""
  CACHE STRING
  "Source commit override for Howdy version output"
 )
endif()
if(Git_FOUND)
  set(HOWDY_GIT_EXECUTABLE "${GIT_EXECUTABLE}")
else()
  set(HOWDY_GIT_EXECUTABLE "")
endif()

check_pie_supported()

check_cxx_source_compiles(
 [=[
  #include <features.h>
  #if !defined(__GLIBC__) || !__GLIBC_PREREQ(2, 36)
  #error GNU libc 2.36 or newer is required
  #endif
  int main() { return 0; }
 ]=]
 HOWDY_HAVE_GLIBC_2_36
)
if(NOT HOWDY_HAVE_GLIBC_2_36)
  message(FATAL_ERROR "GNU libc 2.36 or newer is required.")
endif()
# pidfd_spawn and pidfd_getpid (glibc 2.39) let PAM take a child's pidfd as it spawns the child.
check_cxx_source_compiles(
 [=[
  #include <spawn.h>
  extern "C" {
  #include <sys/pidfd.h>
  }
  int main() {
   int   pidfd   = -1;
   char *argv[1] = {nullptr};
   (void)pidfd_spawn(&pidfd, "/", nullptr, nullptr, argv, argv);
   return pidfd_getpid(pidfd);
  }
 ]=]
 HOWDY_HAVE_PIDFD_SPAWN
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
if(NOT DEFINED CMAKE_UNITY_BUILD)
  set(CMAKE_UNITY_BUILD ON)
endif()
set(CMAKE_OPTIMIZE_DEPENDENCIES ON)

option(
 HOWDY_WARNINGS_AS_ERRORS
 "Treat compiler warnings as errors"
 OFF
)
option(
 HOWDY_USE_CCACHE
 "Use ccache to accelerate C++ recompilation when available"
 ON
)
option(
 HOWDY_ENABLE_PRIVILEGED_TESTS
 "Enable installed PAM/setuid end-to-end tests"
 OFF
)
set(HOWDY_ENABLE_FUZZING
    AUTO
    CACHE STRING "Build libFuzzer targets: AUTO (when libFuzzer links), ON or OFF"
)
set_property(CACHE HOWDY_ENABLE_FUZZING PROPERTY STRINGS AUTO ON OFF)
howdy_parse_fuzzing_mode("${HOWDY_ENABLE_FUZZING}" "${BUILD_TESTING}" howdy_fuzzing_mode)
set(HOWDY_BUILD_FUZZERS OFF)
if(BUILD_TESTING AND NOT howdy_fuzzing_mode STREQUAL "OFF")
  # libFuzzer ships with Clang; probe the exact sanitizer flags used by howdy_add_native_fuzzer.
  cmake_push_check_state(RESET)
  set(CMAKE_REQUIRED_FLAGS "${HOWDY_FUZZER_SANITIZER_FLAGS}")
  set(CMAKE_REQUIRED_LINK_OPTIONS "${HOWDY_FUZZER_SANITIZER_FLAGS}")
  check_cxx_source_compiles(
   [=[
    #include <cstddef>
    #include <cstdint>
    extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *, std::size_t) { return 0; }
   ]=]
   HOWDY_HAVE_LIBFUZZER_SANITIZERS
  )
  cmake_pop_check_state()
  if(HOWDY_HAVE_LIBFUZZER_SANITIZERS)
    set(HOWDY_BUILD_FUZZERS ON)
  elseif(howdy_fuzzing_mode STREQUAL "ON")
    message(
     FATAL_ERROR
     "HOWDY_ENABLE_FUZZING=ON requires a compiler with "
     "${HOWDY_FUZZER_SANITIZER_FLAGS} support (Clang)"
    )
  endif()
endif()
message(STATUS "Howdy libFuzzer targets: ${HOWDY_BUILD_FUZZERS}")

if(HOWDY_USE_CCACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(HOWDY_CCACHE_PROGRAM ccache)
  if(HOWDY_CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${HOWDY_CCACHE_PROGRAM}")
  endif()
endif()

if(BUILD_TESTING AND HOWDY_ENABLE_PRIVILEGED_TESTS)
  howdy_validate_privileged_test_prefix("${CMAKE_INSTALL_PREFIX}")
endif()

howdy_enable_sanitizers()

set(howdy_cxx_compiler "$<COMPILE_LANG_AND_ID:CXX,GNU,Clang>")
add_compile_options(
 # Build performance.
 "$<${howdy_cxx_compiler}:-pipe>"

 # High-signal compiler diagnostics.
 "$<${howdy_cxx_compiler}:-Wall>"
 "$<${howdy_cxx_compiler}:-Wextra>"
 "$<${howdy_cxx_compiler}:-Wpedantic>"
 "$<${howdy_cxx_compiler}:-Wconversion>"
 "$<${howdy_cxx_compiler}:-Wsign-conversion>"
 "$<${howdy_cxx_compiler}:-Wshadow>"
 "$<${howdy_cxx_compiler}:-Wformat=2>"
 "$<${howdy_cxx_compiler}:-Wundef>"
 "$<${howdy_cxx_compiler}:-Wdate-time>"
 "$<${howdy_cxx_compiler}:-Wmissing-declarations>"
 "$<${howdy_cxx_compiler}:-Woverloaded-virtual>"

 # Partial aggregate initialization is intentional. Remaining members are
 # value-initialized by C++, while clang-tidy checks unsafe member state (INV-BUILD-001).
 "$<${howdy_cxx_compiler}:-Wno-missing-field-initializers>"

 # Build hardening.
 "$<${howdy_cxx_compiler}:-fstack-protector-strong>"

 # Enable only in maintainer/CI builds.
 "$<$<AND:$<BOOL:${HOWDY_WARNINGS_AS_ERRORS}>,${howdy_cxx_compiler}>:-Werror>"
)

# Use -Wp, so our undef/redef lands after distro CXXFLAGS using either -D or -Wp,-D under -Werror.
set(howdy_fortify_guard
    "$<AND:${howdy_cxx_compiler},$<CONFIG:Release,RelWithDebInfo,MinSizeRel>>")
add_compile_options(
 "$<${howdy_fortify_guard}:SHELL:-Wp,-U_FORTIFY_SOURCE -Wp,-D_FORTIFY_SOURCE=3>"
)

add_link_options(
 "LINKER:-z,relro"
 "LINKER:-z,now"
 "LINKER:--no-undefined"
 "LINKER:--as-needed"
)

howdy_pkg_check_modules(OPENCV5 IMPORTED_TARGET opencv5>=5.0.0)
howdy_pkg_check_modules(INIREADER IMPORTED_TARGET INIReader>=59)
howdy_pkg_check_modules(YYJSON IMPORTED_TARGET yyjson>=0.12.0)
howdy_pkg_check_modules(LIBCURL IMPORTED_TARGET libcurl>=7.85.0)
howdy_pkg_check_modules(OPENSSL IMPORTED_TARGET openssl)
howdy_pkg_check_modules(LIBEVDEV IMPORTED_TARGET libevdev)

find_path(PAM_INCLUDE_DIR NAMES security/pam_modules.h REQUIRED)
find_library(PAM_LIBRARY NAMES pam REQUIRED)
add_library(PAM::PAM UNKNOWN IMPORTED)
set_target_properties(
 PAM::PAM
 PROPERTIES
  IMPORTED_LOCATION "${PAM_LIBRARY}"
  INTERFACE_INCLUDE_DIRECTORIES "${PAM_INCLUDE_DIR}"
)

add_library(howdy_opencv INTERFACE)
target_include_directories(
 howdy_opencv SYSTEM INTERFACE ${OPENCV5_INCLUDE_DIRS}
)
target_link_libraries(howdy_opencv INTERFACE PkgConfig::OPENCV5)

set(HOWDY_PAM_DIR "" CACHE PATH "pam_howdy destination directory")
set(HOWDY_CONFIG_DIR "" CACHE PATH "Howdy configuration directory")
set(HOWDY_MODELS_DIR "" CACHE PATH "OpenCV ONNX models directory")
set(HOWDY_USER_MODELS_DIR "" CACHE PATH "User models directory")
set(HOWDY_LOG_PATH "/var/log/howdy" CACHE PATH "Howdy log directory")
option(
 HOWDY_INSTALL_AUTH_HELPER_SETUID
 "Install howdy-auth-helper with setuid permissions"
 ON
)
set(
 HOWDY_AUTH_HELPER_PATH
 ""
 CACHE FILEPATH
 "Path used by PAM to execute the privileged auth helper"
)
set(
 HOWDY_LICENSES_INSTALL_DIR
 "${CMAKE_INSTALL_DOCDIR}"
 CACHE STRING
 "Directory for Howdy license and third-party notice files"
)

if(BUILD_TESTING AND HOWDY_ENABLE_PRIVILEGED_TESTS)
  if(HOWDY_PAM_DIR STREQUAL "")
    set(HOWDY_PAM_DIR "${CMAKE_INSTALL_PREFIX}/lib/security")
  endif()
  if(HOWDY_CONFIG_DIR STREQUAL "")
    set(HOWDY_CONFIG_DIR "${CMAKE_INSTALL_PREFIX}/etc/howdy")
  endif()
  if(HOWDY_MODELS_DIR STREQUAL "")
    set(HOWDY_MODELS_DIR "${CMAKE_INSTALL_PREFIX}/share/howdy/models")
  endif()
  if(HOWDY_USER_MODELS_DIR STREQUAL "")
    set(HOWDY_USER_MODELS_DIR "${CMAKE_INSTALL_PREFIX}/etc/howdy/models")
  endif()
  if(HOWDY_LOG_PATH STREQUAL "/var/log/howdy")
    set(HOWDY_LOG_PATH "${CMAKE_INSTALL_PREFIX}/var/log/howdy")
  endif()
endif()

if(HOWDY_PAM_DIR STREQUAL "")
  set(HOWDY_PAM_DIR "${CMAKE_INSTALL_FULL_LIBDIR}/security")
endif()
if(HOWDY_CONFIG_DIR STREQUAL "")
  set(HOWDY_CONFIG_DIR "${CMAKE_INSTALL_FULL_SYSCONFDIR}/howdy")
endif()
if(HOWDY_MODELS_DIR STREQUAL "")
  set(HOWDY_MODELS_DIR "${CMAKE_INSTALL_FULL_DATADIR}/howdy/models")
endif()
if(HOWDY_USER_MODELS_DIR STREQUAL "")
  set(HOWDY_USER_MODELS_DIR "${HOWDY_CONFIG_DIR}/models")
endif()

foreach(path IN ITEMS HOWDY_PAM_DIR HOWDY_CONFIG_DIR HOWDY_MODELS_DIR
                      HOWDY_USER_MODELS_DIR HOWDY_LOG_PATH)
  cmake_path(ABSOLUTE_PATH ${path} BASE_DIRECTORY "${CMAKE_INSTALL_PREFIX}" NORMALIZE)
endforeach()

set(HOWDY_CONFIG_PATH "${HOWDY_CONFIG_DIR}/config.ini")
cmake_path(NORMAL_PATH HOWDY_CONFIG_PATH)
set(
 HOWDY_PACKAGED_CONFIG_PATH
 "${PROJECT_BINARY_DIR}/generated/config/config.ini"
)
set(HOWDY_PACKAGED_CONFIG_CANDIDATE_PATH "${HOWDY_PACKAGED_CONFIG_PATH}.candidate")
set(HOWDY_PACKAGED_CONFIG_SCRIPT "${PROJECT_SOURCE_DIR}/cmake/packaged_config.cmake")
set(HOWDY_HELPER_DIR "${CMAKE_INSTALL_FULL_LIBEXECDIR}/howdy")
set(HOWDY_COMPARE_PROCESS_PATH "${HOWDY_HELPER_DIR}/howdy-compare")
if(HOWDY_AUTH_HELPER_PATH STREQUAL "")
  set(HOWDY_AUTH_HELPER_PATH "${HOWDY_HELPER_DIR}/howdy-auth-helper")
endif()

cmake_path(NORMAL_PATH HOWDY_HELPER_DIR)
cmake_path(NORMAL_PATH HOWDY_COMPARE_PROCESS_PATH)
cmake_path(ABSOLUTE_PATH HOWDY_AUTH_HELPER_PATH BASE_DIRECTORY "${CMAKE_INSTALL_PREFIX}" NORMALIZE)

# CMake emits install destinations into quoted script arguments. Reject syntax
# it cannot represent safely; runtime-only paths are escaped separately below.
foreach(path IN ITEMS CMAKE_INSTALL_PREFIX CMAKE_INSTALL_BINDIR
                      CMAKE_INSTALL_LIBEXECDIR CMAKE_INSTALL_DATADIR
                      CMAKE_INSTALL_LOCALEDIR CMAKE_INSTALL_MANDIR
                      HOWDY_PAM_DIR HOWDY_CONFIG_DIR HOWDY_MODELS_DIR
                      HOWDY_USER_MODELS_DIR HOWDY_LICENSES_INSTALL_DIR)
  foreach(character IN ITEMS "\"" ";" "\\" "\n" "\r")
    string(FIND "${${path}}" "${character}" position)
    if(NOT position EQUAL -1)
      message(FATAL_ERROR "${path} contains unsupported install path characters")
    endif()
  endforeach()
  foreach(expression IN ITEMS [=[${]=] [=[$ENV{]=] [=[$CACHE{]=] [=[$<]=])
    string(FIND "${${path}}" "${expression}" position)
    if(NOT position EQUAL -1)
      message(FATAL_ERROR "${path} contains CMake expression syntax")
    endif()
  endforeach()
  cmake_path(NORMAL_PATH ${path})
endforeach()

if(BUILD_TESTING AND HOWDY_ENABLE_PRIVILEGED_TESTS)
  howdy_validate_privileged_test_paths(
  CMAKE_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}"
  CMAKE_INSTALL_BINDIR "${CMAKE_INSTALL_FULL_BINDIR}"
  CMAKE_INSTALL_DATADIR "${CMAKE_INSTALL_FULL_DATADIR}"
  CMAKE_INSTALL_LOCALEDIR "${CMAKE_INSTALL_FULL_LOCALEDIR}"
  CMAKE_INSTALL_MANDIR "${CMAKE_INSTALL_FULL_MANDIR}"
  HOWDY_PAM_DIR "${HOWDY_PAM_DIR}"
  HOWDY_CONFIG_DIR "${HOWDY_CONFIG_DIR}"
  HOWDY_MODELS_DIR "${HOWDY_MODELS_DIR}"
  HOWDY_USER_MODELS_DIR "${HOWDY_USER_MODELS_DIR}"
  HOWDY_LOG_PATH "${HOWDY_LOG_PATH}"
  HOWDY_HELPER_DIR "${HOWDY_HELPER_DIR}"
  HOWDY_AUTH_HELPER_PATH "${HOWDY_AUTH_HELPER_PATH}"
  HOWDY_LICENSES_INSTALL_DIR "${HOWDY_LICENSES_INSTALL_DIR}"
 )
endif()
set(HOWDY_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${HOWDY_GENERATED_INCLUDE_DIR}")
# Each generated header has its own include root, exposed only through its INTERFACE target.
set(HOWDY_GENERATED_VERSION_DIR "${HOWDY_GENERATED_INCLUDE_DIR}/version")
set(HOWDY_GENERATED_VERSION_HEADER "${HOWDY_GENERATED_VERSION_DIR}/howdy/version.hpp")
set(HOWDY_GENERATED_INSTALL_PATHS_DIR "${HOWDY_GENERATED_INCLUDE_DIR}/install_paths")
set(HOWDY_INCLUDE_DIR "${PROJECT_SOURCE_DIR}/src/version/include")
set(HOWDY_CMAKE_DIR "${PROJECT_SOURCE_DIR}/cmake")
set(
 HOWDY_VERSION_TEMPLATE
 "${HOWDY_INCLUDE_DIR}/howdy/version.hpp.in"
)
set(
 HOWDY_VERSION_GENERATOR
 "${HOWDY_CMAKE_DIR}/generate_version.cmake"
)
add_custom_target(
 howdy_version_metadata ALL
 COMMAND
  "${CMAKE_COMMAND}"
  "-DHOWDY_VERSION_TEMPLATE=${HOWDY_VERSION_TEMPLATE}"
  "-DHOWDY_VERSION_OUTPUT=${HOWDY_GENERATED_VERSION_HEADER}"
  "-DHOWDY_PROJECT_VERSION=${PROJECT_VERSION}"
  "-DHOWDY_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
  "-DHOWDY_GIT_EXECUTABLE=${HOWDY_GIT_EXECUTABLE}"
  "-DHOWDY_GIT_COMMIT=${HOWDY_GIT_COMMIT}"
  -P "${HOWDY_VERSION_GENERATOR}"
 BYPRODUCTS "${HOWDY_GENERATED_VERSION_HEADER}"
 DEPENDS
  "${HOWDY_VERSION_GENERATOR}"
  "${HOWDY_VERSION_TEMPLATE}"
 COMMENT "Generating Howdy version metadata"
 VERBATIM
)

file(
 WRITE "${PROJECT_BINARY_DIR}/cmake_install_prefix.txt"
 "${CMAKE_INSTALL_PREFIX}"
)
configure_file(
 "${CMAKE_CURRENT_SOURCE_DIR}/cmake/install_prefix_guard.cmake.in"
 "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake"
 @ONLY
)
install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

howdy_install(
 FILES
  "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
  "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/licenses/YUNET-MIT.txt"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/licenses/SFACE-APACHE-2.0.txt"
 DESTINATION "${HOWDY_LICENSES_INSTALL_DIR}"
)

foreach(path IN ITEMS HOWDY_CONFIG_PATH HOWDY_MODELS_DIR HOWDY_USER_MODELS_DIR
                      HOWDY_LOG_PATH HOWDY_COMPARE_PROCESS_PATH HOWDY_AUTH_HELPER_PATH)
  set("${path}_CPP" "${${path}}")
  string(REPLACE "\\" "\\\\" ${path}_CPP "${${path}_CPP}")
  string(REPLACE "\"" "\\\"" ${path}_CPP "${${path}_CPP}")
  string(REPLACE "\n" "\\n" ${path}_CPP "${${path}_CPP}")
  string(REPLACE "\r" "\\r" ${path}_CPP "${${path}_CPP}")
endforeach()
configure_file(
 "${CMAKE_CURRENT_SOURCE_DIR}/src/install_paths/install_paths.hpp.in"
 "${HOWDY_GENERATED_INSTALL_PATHS_DIR}/install_paths/install_paths.hpp"
 @ONLY
)

# The configured install locations (install_paths/install_paths.hpp).
add_library(howdy_install_paths INTERFACE)
target_include_directories(howdy_install_paths INTERFACE "${HOWDY_GENERATED_INSTALL_PATHS_DIR}")

# Build version metadata (howdy/version.hpp, regenerated on every build) and its formatting.
add_library(howdy_version INTERFACE)
target_include_directories(
  howdy_version INTERFACE "${HOWDY_GENERATED_VERSION_DIR}" "${PROJECT_SOURCE_DIR}/src/version/include"
)
add_dependencies(howdy_version howdy_version_metadata)

include(cmake/compile_commands.cmake)

function(howdy_configure_common_target target)
  howdy_defer_compile_commands_mirror(${target})
endfunction()

# Transitional include roots while modules still share one include space: every module's public
# include/ and private src/ directory, and its tests/include for test targets. Each module gets
# its own PUBLIC/PRIVATE include directories when it moves to howdy_add_module().
file(GLOB HOWDY_LEGACY_INCLUDE_DIRS LIST_DIRECTORIES true "${PROJECT_SOURCE_DIR}/src/*/include"
     "${PROJECT_SOURCE_DIR}/src/*/src")
file(GLOB HOWDY_LEGACY_TEST_INCLUDE_DIRS LIST_DIRECTORIES true
     "${PROJECT_SOURCE_DIR}/src/*/tests/include")
list(APPEND HOWDY_LEGACY_TEST_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/tests/include")

function(howdy_configure_native_target target)
  howdy_configure_common_target(${target})
  target_include_directories(${target} PRIVATE ${HOWDY_LEGACY_INCLUDE_DIRS})
endfunction()

function(howdy_configure_pam_target target)
  howdy_configure_native_target(${target})
endfunction()

function(howdy_configure_native_test_target target)
  howdy_configure_native_target(${target})
  target_include_directories(${target} PRIVATE ${HOWDY_LEGACY_TEST_INCLUDE_DIRS})
endfunction()

function(howdy_configure_pam_test_target target)
  howdy_configure_native_test_target(${target})
endfunction()

function(howdy_assert_binary_result test_name target status stdout stderr)
  add_test(
  NAME ${test_name}
  COMMAND
   "${CMAKE_COMMAND}"
   "-DBINARY=$<TARGET_FILE:${target}>"
   "-DEMULATOR=${howdy_test_emulator}"
   "-DEXPECTED_STATUS=${status}"
   "-DEXPECTED_STDOUT=${stdout}"
   "-DEXPECTED_STDERR=${stderr}"
   "-DARGUMENTS=${ARGN}"
   -P "${PROJECT_SOURCE_DIR}/cmake/assert_binary_result.cmake"
 )
endfunction()

function(howdy_assert_binary_result_nonroot test_name target status stdout stderr)
  if(CMAKE_CROSSCOMPILING)
    howdy_assert_binary_result(${test_name} ${target} ${status}
                              "${stdout}" "${stderr}" ${ARGN})
  else()
    howdy_assert_binary_result(${test_name} howdy_nonroot_launcher ${status}
                              "${stdout}" "${stderr}" "$<TARGET_FILE:${target}>" ${ARGN})
  endif()
endfunction()

# set_tests_properties for tests registered in any directory already processed: modules register
# their own tests, while shared fixtures (such as the security work directory) apply across them.
function(howdy_set_tests_properties)
  cmake_parse_arguments(PARSE_ARGV 0 arg "" "" "PROPERTIES")
  if(NOT arg_UNPARSED_ARGUMENTS OR NOT arg_PROPERTIES)
    message(FATAL_ERROR "Usage: howdy_set_tests_properties(<test>... PROPERTIES <name> <value>...)")
  endif()
  set(pending "${PROJECT_SOURCE_DIR}")
  set(remaining ${arg_UNPARSED_ARGUMENTS})
  while(pending AND remaining)
    list(POP_FRONT pending directory)
    get_property(subdirectories DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    list(APPEND pending ${subdirectories})
    get_property(directory_tests DIRECTORY "${directory}" PROPERTY TESTS)
    foreach(test IN LISTS directory_tests)
      if(test IN_LIST remaining)
        set_tests_properties(${test} DIRECTORY "${directory}" PROPERTIES ${arg_PROPERTIES})
        list(REMOVE_ITEM remaining ${test})
      endif()
    endforeach()
  endwhile()
  if(remaining)
    message(FATAL_ERROR "howdy_set_tests_properties: no test named ${remaining}")
  endif()
endfunction()

add_library(
 howdy_command_catalog
 STATIC
 src/command_catalog/src/command_catalog.cpp
 src/command_catalog/src/command_catalog/validation.cpp
)
howdy_configure_native_target(howdy_command_catalog)

add_library(
 howdy_pam_option_catalog
 STATIC
 src/pam_catalog/src/pam_option_catalog.cpp
)
howdy_configure_native_target(howdy_pam_option_catalog)

# The generated manual pages, also read by native-howdy-docs.
set(HOWDY_MAN1_PATH "${PROJECT_BINARY_DIR}/docs/howdy.1")
set(HOWDY_MAN5_PATH "${PROJECT_BINARY_DIR}/docs/howdy.ini.5")
set(HOWDY_MAN8_PATH "${PROJECT_BINARY_DIR}/docs/pam_howdy.8")

add_subdirectory(src)
add_subdirectory(bin)
add_subdirectory(tools)
add_subdirectory(docs)
add_subdirectory(completions)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
howdy_set_test_timeouts()

get_property(destinations GLOBAL PROPERTY HOWDY_INSTALL_DESTINATIONS)
file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/install_destinations-$<CONFIG>.txt"
     CONTENT "${destinations}")
configure_file(cmake/install_preflight.cmake.in install_preflight.cmake.in @ONLY)
file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake"
     INPUT "${PROJECT_BINARY_DIR}/install_preflight.cmake.in")
