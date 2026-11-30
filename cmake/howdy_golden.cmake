# Golden artifact tests: a generator's output is compared with a committed file so that a change to
# linked libraries, exported symbols, the seccomp filter, the install tree, or the test inventory
# shows up as a reviewed diff instead of passing silently.
#
# howdy_add_golden_test(<name> GOLDEN <file> [SUPERSET]
#                       {COMMAND <argv...> | SCRIPT <file.cmake> [DEFINES <VAR=value>...]})
#
# COMMAND output is the generator's stdout. A SCRIPT is included by cmake/golden_check.cmake with
# each DEFINES entry set, and returns its output in GOLDEN_OUTPUT. SUPERSET passes while every
# golden line is still present (new lines are reported, not failed). Every golden test carries the
# `golden` label. Run with HOWDY_UPDATE_GOLDENS=1 to rewrite the golden files from this build.
function(howdy_add_golden_test name)
  cmake_parse_arguments(PARSE_ARGV 1 arg "SUPERSET" "GOLDEN;SCRIPT" "COMMAND;DEFINES")
  if(arg_UNPARSED_ARGUMENTS OR NOT DEFINED arg_GOLDEN)
    message(FATAL_ERROR "Unsupported howdy_add_golden_test rule: ${ARGV}")
  endif()
  if((DEFINED arg_COMMAND AND DEFINED arg_SCRIPT)
     OR (NOT DEFINED arg_COMMAND AND NOT DEFINED arg_SCRIPT))
    message(FATAL_ERROR "howdy_add_golden_test(${name}) needs exactly one of COMMAND or SCRIPT")
  endif()
  if(DEFINED arg_DEFINES AND NOT DEFINED arg_SCRIPT)
    message(FATAL_ERROR "howdy_add_golden_test(${name}): DEFINES applies only to SCRIPT")
  endif()

  cmake_path(ABSOLUTE_PATH arg_GOLDEN BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
  set(mode EXACT)
  if(arg_SUPERSET)
    set(mode SUPERSET)
  endif()

  set(generator_args)
  if(DEFINED arg_COMMAND)
    # Escape the list so the whole argv stays one -D argument when generator_args expands.
    string(REPLACE ";" "\\;" command_text "${arg_COMMAND}")
    list(APPEND generator_args "-DGOLDEN_COMMAND=${command_text}")
  else()
    cmake_path(ABSOLUTE_PATH arg_SCRIPT BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
    list(APPEND generator_args "-DGOLDEN_SCRIPT=${arg_SCRIPT}")
    foreach(definition IN LISTS arg_DEFINES)
      if(NOT definition MATCHES "^[A-Za-z_][A-Za-z0-9_]*=")
        message(FATAL_ERROR "howdy_add_golden_test(${name}): bad DEFINES entry '${definition}'")
      endif()
      list(APPEND generator_args "-D${definition}")
    endforeach()
  endif()

  add_test(
    NAME ${name}
    COMMAND
      "${CMAKE_COMMAND}"
      "-DGOLDEN_NAME=${name}"
      "-DGOLDEN_FILE=${arg_GOLDEN}"
      "-DGOLDEN_ACTUAL=${PROJECT_BINARY_DIR}/golden/${name}.txt"
      "-DGOLDEN_MODE=${mode}"
      "-DGOLDEN_BUILD_DIR=${PROJECT_BINARY_DIR}"
      ${generator_args}
      -P "${PROJECT_SOURCE_DIR}/cmake/golden_check.cmake"
  )
  set_tests_properties(${name} PROPERTIES LABELS golden)
  if(DEFINED arg_DEFINES AND arg_SCRIPT MATCHES "needed_libraries\\.cmake$")
    # Sanitizer runtimes are linked dependencies of an instrumented build.
    set_property(TEST ${name} APPEND PROPERTY LABELS no-sanitizer)
  endif()
endfunction()
