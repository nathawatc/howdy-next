cmake_minimum_required(VERSION 3.31)

# Drives tests/cmake/link_closure_fixture through each forbidden-edge class that
# howdy_check_forbidden_closure() must reject, and checks the actionable message format.
foreach(required IN ITEMS HOWDY_SOURCE_DIR HOWDY_TEST_ROOT HOWDY_CMAKE_GENERATOR)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "link_closure_test.cmake: ${required} is required")
  endif()
endforeach()
file(REMOVE_RECURSE "${HOWDY_TEST_ROOT}")

function(run_case name)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "EXPECT")
  execute_process(
    COMMAND "${CMAKE_COMMAND}"
            -S "${HOWDY_SOURCE_DIR}/tests/cmake/link_closure_fixture"
            -B "${HOWDY_TEST_ROOT}/${name}"
            -G "${HOWDY_CMAKE_GENERATOR}"
            "-DHOWDY_SOURCE_DIR=${HOWDY_SOURCE_DIR}"
            "-DCASE=${name}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  set(combined "${output}\n${error}")
  if(NOT DEFINED arg_EXPECT)
    if(NOT result EQUAL 0)
      message(FATAL_ERROR "Case ${name}: expected success, got ${result}:\n${combined}")
    endif()
    return()
  endif()
  if(NOT result STREQUAL "1")
    message(FATAL_ERROR "Case ${name}: expected failure, got ${result}:\n${combined}")
  endif()
  foreach(fragment IN LISTS arg_EXPECT)
    string(FIND "${combined}" "${fragment}" position)
    if(position EQUAL -1)
      message(FATAL_ERROR "Case ${name}: missing '${fragment}' in:\n${combined}")
    endif()
  endforeach()
  foreach(field IN ITEMS why fix docs)
    if(NOT combined MATCHES "\n  ${field}: +[^ \n]")
      message(FATAL_ERROR "Case ${name}: no non-empty '${field}:' line in:\n${combined}")
    endif()
  endforeach()
endfunction()

run_case(clean)
run_case(link-only EXPECT
  "HOWDY-FIXTURE-FORBIDDEN" "root links forbidden banned (root -> middle -> banned)"
  "why:  FIXTURE-INVARIANT" "fix:  fixture fix" "docs: fixture docs")
run_case(regex EXPECT "root links forbidden helper_testing (root -> helper_testing)")
run_case(plain-item EXPECT "root links forbidden -lforbidden (root -> middle -> -lforbidden)")
run_case(unprovable EXPECT "HOWDY-LINK-GENEX" "root links '$<$<BOOL:ON>:leaf>'")
