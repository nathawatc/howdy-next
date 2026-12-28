cmake_minimum_required(VERSION 3.31)

# INV-PAM-CFG-001: config_defaults/default_runtime_config.hpp must refuse to compile wherever
# howdy_pam defines HOWDY_RUNTIME_CONFIG_EXPLICIT_PATH_ONLY, and compile elsewhere.
foreach(required IN ITEMS COMPILER INCLUDE_DIRS HOWDY_TEST_ROOT)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "explicit_config_guard_test.cmake: ${required} is required")
  endif()
endforeach()
file(REMOVE_RECURSE "${HOWDY_TEST_ROOT}")
set(source "${HOWDY_TEST_ROOT}/guard.cpp")
file(WRITE "${source}" "#include \"config_defaults/default_runtime_config.hpp\"\n")

string(REPLACE "|" ";" include_dirs "${INCLUDE_DIRS}")
set(include_flags)
foreach(directory IN LISTS include_dirs)
  list(APPEND include_flags "-I${directory}")
endforeach()

function(compile output result)
  execute_process(
    COMMAND "${COMPILER}" -std=c++23 -fsyntax-only ${include_flags} ${ARGN} "${source}"
    RESULT_VARIABLE compile_result
    OUTPUT_VARIABLE compile_output
    ERROR_VARIABLE compile_output
  )
  set(${output} "${compile_output}" PARENT_SCOPE)
  set(${result} "${compile_result}" PARENT_SCOPE)
endfunction()

compile(plain_output plain_result)
if(NOT plain_result EQUAL 0)
  message(FATAL_ERROR "The config defaults header must compile outside PAM:\n${plain_output}")
endif()
compile(pam_output pam_result -DHOWDY_RUNTIME_CONFIG_EXPLICIT_PATH_ONLY)
if(NOT pam_result STREQUAL "1")
  message(FATAL_ERROR "Expected compiler rejection, got ${pam_result} under "
                      "HOWDY_RUNTIME_CONFIG_EXPLICIT_PATH_ONLY")
endif()
string(FIND "${pam_output}" "INV-PAM-CFG-001" position)
if(position EQUAL -1)
  message(FATAL_ERROR "The failure was not the explicit-path guard:\n${pam_output}")
endif()
