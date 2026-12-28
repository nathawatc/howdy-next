cmake_minimum_required(VERSION 3.31)

# Drives tests/cmake/module_rules_fixture through each module-graph rule howdy_finalize_modules()
# must enforce, and checks the actionable message format.
foreach(required IN ITEMS HOWDY_SOURCE_DIR HOWDY_TEST_ROOT HOWDY_CMAKE_GENERATOR)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "module_rules_test.cmake: ${required} is required")
  endif()
endforeach()
file(REMOVE_RECURSE "${HOWDY_TEST_ROOT}")

function(run_case name)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "EXPECT")
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${HOWDY_SOURCE_DIR}/tests/cmake/module_rules_fixture"
            -B "${HOWDY_TEST_ROOT}/${name}" -G "${HOWDY_CMAKE_GENERATOR}"
            "-DHOWDY_SOURCE_DIR=${HOWDY_SOURCE_DIR}" "-DCASE=${name}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE output
  )
  if(NOT DEFINED arg_EXPECT)
    if(NOT result EQUAL 0)
      message(FATAL_ERROR "Case ${name}: expected success, got ${result}:\n${output}")
    endif()
    if(NOT EXISTS "${HOWDY_TEST_ROOT}/${name}/module_graph.json")
      message(FATAL_ERROR "Case ${name}: no module_graph.json")
    endif()
    return()
  endif()
  if(NOT result STREQUAL "1")
    message(FATAL_ERROR "Case ${name}: expected failure, got ${result}:\n${output}")
  endif()
  foreach(fragment IN LISTS arg_EXPECT)
    string(FIND "${output}" "${fragment}" position)
    if(position EQUAL -1)
      message(FATAL_ERROR "Case ${name}: missing '${fragment}' in:\n${output}")
    endif()
  endforeach()
  foreach(field IN ITEMS why fix docs)
    if(NOT output MATCHES "\n  ${field}: +[^ \n]")
      message(FATAL_ERROR "Case ${name}: no non-empty '${field}:' line in:\n${output}")
    endif()
  endforeach()
endfunction()

run_case(clean)
run_case(impure EXPECT "HOWDY-LAYER" "pure module user links howdy_system (os_boundary)")
run_case(impure_imported EXPECT "HOWDY-LAYER" "pure module user links external_os (external)")
run_case(impure_plain EXPECT "HOWDY-LAYER" "pure module user links dl (external)")
run_case(cycle EXPECT "HOWDY-LAYER" "depend on each other")
run_case(opencv EXPECT "HOWDY-LAYER" "user links howdy_opencv")
run_case(compare_opencv EXPECT "HOWDY-LAYER" "compare links howdy_opencv")
run_case(compare_import EXPECT "HOWDY-LAYER" "compare links howdy_opencv")
run_case(unmanaged EXPECT "HOWDY-UNMANAGED-TARGET" "stray is not a module")
run_case(missing_module EXPECT "HOWDY-UNMANAGED-TARGET"
         "configured directory src/rogue registers no module")
run_case(duplicate_module EXPECT "HOWDY-UNMANAGED-TARGET"
         "configured directory src/dup registers multiple modules")
run_case(valid_src_layout)
run_case(private_include EXPECT "HOWDY-INC-CLOSURE" "foreign or private include root")
