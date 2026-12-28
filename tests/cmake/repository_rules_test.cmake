cmake_minimum_required(VERSION 3.31)

# Runs a repository rule checker (CHECKER: module_boundaries) against
# tests/cmake/fixtures/<CHECKER>/. The base tree must pass. Every other directory is overlaid on
# the base and must fail with HOWDY-<RULE>, where <RULE> is the directory name up to its first
# '.', and every finding must carry non-empty why:, fix: and docs: lines.
foreach(required IN ITEMS HOWDY_SOURCE_DIR HOWDY_TEST_ROOT CHECKER)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "repository_rules_test.cmake: ${required} is required")
  endif()
endforeach()
set(fixtures "${HOWDY_SOURCE_DIR}/tests/cmake/fixtures/${CHECKER}")
if(NOT IS_DIRECTORY "${fixtures}/base")
  message(FATAL_ERROR "No fixture base at ${fixtures}/base")
endif()
file(REMOVE_RECURSE "${HOWDY_TEST_ROOT}")

function(run_case name)
  set(case_root "${HOWDY_TEST_ROOT}/${name}")
  file(MAKE_DIRECTORY "${case_root}")
  file(COPY "${fixtures}/base/" DESTINATION "${case_root}")
  if(NOT name STREQUAL "base")
    # file(COPY) skips a destination with the same timestamp, so overlay files are copied one by
    # one to replace the base's.
    file(GLOB_RECURSE overlay LIST_DIRECTORIES false RELATIVE "${fixtures}/${name}"
         "${fixtures}/${name}/*")
    foreach(path IN LISTS overlay)
      cmake_path(GET path PARENT_PATH parent)
      file(MAKE_DIRECTORY "${case_root}/${parent}")
      file(COPY_FILE "${fixtures}/${name}/${path}" "${case_root}/${path}")
    endforeach()
  endif()
  set(arguments "-DSOURCE_DIR=${case_root}")
  if(CHECKER STREQUAL "module_boundaries")
    list(APPEND arguments "-DMODULE_GRAPH=${case_root}/module_graph.json")
  endif()
  if(EXISTS "${case_root}/tests.txt")
    list(APPEND arguments "-DTEST_LIST=${case_root}/tests.txt")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" ${arguments} -P "${HOWDY_SOURCE_DIR}/cmake/${CHECKER}.cmake"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  set(combined "${output}${error}")
  if(name STREQUAL "base")
    if(NOT result EQUAL 0)
      message(FATAL_ERROR "${CHECKER}: the clean fixture failed:\n${combined}")
    endif()
    return()
  endif()
  string(REGEX REPLACE "\\..*$" "" rule "${name}")
  if(NOT result STREQUAL "1")
    message(FATAL_ERROR
            "${CHECKER} case ${name}: expected HOWDY-${rule}, got ${result}:\n${combined}")
  endif()
  string(FIND "${combined}" "HOWDY-${rule} " position)
  if(position EQUAL -1)
    message(FATAL_ERROR "${CHECKER} case ${name}: no HOWDY-${rule} finding in:\n${combined}")
  endif()
  if(EXISTS "${fixtures}/${name}/expected_match.txt")
    file(READ "${fixtures}/${name}/expected_match.txt" expected_match)
    string(STRIP "${expected_match}" expected_match)
    string(FIND "${combined}" "${expected_match}" match_pos)
    if(match_pos EQUAL -1)
      message(
        FATAL_ERROR
        "${CHECKER} case ${name}: expected '${expected_match}' in:\n${combined}"
      )
    endif()
  endif()
  # Count blocks on a copy without ';', which would split the match lists.
  string(REPLACE ";" "," combined "${combined}")
  string(CONCAT block_regex "HOWDY-[A-Z0-9-]+ [^\n]*:[0-9]+: [^\n]+\n  why:  [^\n]+\n"
                           "  fix:  [^\n]+\n  docs: [^\n]+")
  string(REGEX MATCHALL "${block_regex}" complete "${combined}")
  string(REGEX MATCHALL "HOWDY-[A-Z0-9-]+ [^\n]*:[0-9]+: " starts "${combined}")
  list(LENGTH complete complete_count)
  list(LENGTH starts start_count)
  if(NOT complete_count EQUAL start_count)
    message(FATAL_ERROR "${CHECKER} case ${name}: a finding lacks why:, fix: or docs:\n${combined}")
  endif()
endfunction()

run_case(base)
file(GLOB cases LIST_DIRECTORIES true RELATIVE "${fixtures}" "${fixtures}/*")
list(REMOVE_ITEM cases base)
list(SORT cases)
foreach(name IN LISTS cases)
  if(IS_DIRECTORY "${fixtures}/${name}")
    run_case("${name}")
  endif()
endforeach()
list(LENGTH cases case_count)
message(STATUS "${CHECKER}: base and ${case_count} rule cases behave as expected")
