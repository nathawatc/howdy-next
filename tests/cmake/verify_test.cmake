cmake_minimum_required(VERSION 3.31)

# Checks cmake/verify.cmake's tier computation and its output contract without running any gate.
foreach(required IN ITEMS HOWDY_SOURCE_DIR HOWDY_TEST_ROOT)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "verify_test.cmake: ${required} is required")
  endif()
endforeach()
include("${HOWDY_SOURCE_DIR}/cmake/verify_tier.cmake")
file(REMOVE_RECURSE "${HOWDY_TEST_ROOT}")

# <expected tier>|<path>
set(tier_cases
  "1|src/cli/src/add.cpp"
  "1|src/vision/src/face_model.cpp"
  "1|src/config/src/config_schema.cpp"
  "1|src/storage/src/user_model_codec.cpp"
  "1|src/cli/tests/add_test.cpp"
  "1|README.md"
  "1|AGENTS.md"
  "2|src/compare_privileges/src/seccomp/seccomp.cpp"
  "2|src/support/include/support/file_security.hpp"
  "2|src/storage/src/user_model_store/transaction.cpp"
  "2|src/storage/src/user_model_store/mutations.cpp"
  "2|src/config/src/config_utils/file_ops.cpp"
  "2|src/pam/src/runtime/child_process.cpp"
  "2|src/runtime_descriptors/src/runtime_descriptors.cpp"
  "2|src/config/CMakeLists.txt"
  "2|cmake/verify.cmake"
  "2|CMakeLists.txt"
  "2|src/CMakeLists.txt"
  "2|bin/pam_howdy/CMakeLists.txt"
  "1|src/cli/tests/CMakeLists.txt"
  "2|CMakePresets.json"
  "2|.clang-tidy"
  "2|tests/cmake/lint_suppressions.txt"
  "2|tests/cmake/test_suppression_budget.txt"
  "2|docs/INVARIANTS.md"
  "2|tests/golden/install_tree.txt"
  "2|.github/workflows/review_tier.yml"
  "2|flake.nix"
)
foreach(case IN LISTS tier_cases)
  string(REGEX REPLACE "\\|.*$" "" expected "${case}")
  string(REGEX REPLACE "^[^|]*\\|" "" path "${case}")
  howdy_review_tier("${path}" tier)
  if(NOT tier STREQUAL expected)
    message(FATAL_ERROR "${path}: tier ${tier}, expected ${expected}")
  endif()
endforeach()
howdy_review_tier("src/cli/src/add.cpp;src/pam/src/module/auth_flow.cpp" mixed)
if(NOT mixed EQUAL 2)
  message(FATAL_ERROR "the highest tier in a change must win, got ${mixed}")
endif()
howdy_review_tier("" empty)
if(NOT empty EQUAL 1)
  message(FATAL_ERROR "an empty change must be Tier 1, got ${empty}")
endif()

function(run_verify output result)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" "-DVERIFY_DIR=${HOWDY_TEST_ROOT}" ${ARGN}
            -P "${HOWDY_SOURCE_DIR}/cmake/verify.cmake"
    RESULT_VARIABLE run_result
    OUTPUT_VARIABLE run_output
    ERROR_VARIABLE run_error
  )
  set(${output} "${run_output}${run_error}" PARENT_SCOPE)
  set(${result} "${run_result}" PARENT_SCOPE)
endfunction()

function(expect text fragment context)
  string(FIND "${text}" "${fragment}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "${context}: missing '${fragment}' in:\n${text}")
  endif()
endfunction()

# The PR workflow reads these lines.
run_verify(tier_output tier_result -DPRINT_TIER=ON
           "-DPATHS=src/pam/src/module/auth_flow.cpp,cmake/x.cmake")
expect("${tier_output}" "TIER=2\n" "PRINT_TIER")
expect("${tier_output}" "TIER2_PATH=src/pam/src/module/auth_flow.cpp\n" "PRINT_TIER")
expect("${tier_output}" "REQUIRES=G10\n" "PRINT_TIER")
expect("${tier_output}" "REQUIRES=G11\n" "PRINT_TIER")
run_verify(descriptors_output descriptors_result -DPRINT_TIER=ON
           "-DGRAPH=${HOWDY_TEST_ROOT}/missing-graph.json"
           "-DPATHS=src/runtime_descriptors/src/runtime_descriptors.cpp")
expect("${descriptors_output}" "TIER=2\n" "runtime descriptors without module graph")
expect("${descriptors_output}" "REQUIRES=G10\n" "runtime descriptor gate")
run_verify(module_build_output module_build_result -DPRINT_TIER=ON
           "-DPATHS=src/config/CMakeLists.txt")
expect("${module_build_output}" "REQUIRES=G11\n" "converted module build gate")
run_verify(tier1_output tier1_result -DPRINT_TIER=ON "-DPATHS=src/cli/src/add.cpp")
expect("${tier1_output}" "TIER=1\n" "PRINT_TIER Tier 1")
string(FIND "${tier1_output}" "REQUIRES=" requires_position)
if(NOT requires_position EQUAL -1)
  message(FATAL_ERROR "a Tier 1 CLI change must not require G10 or G11:\n${tier1_output}")
endif()

# A dry run plans every gate in order and ends with the contract line.
run_verify(plan_output plan_result -DDRY_RUN=ON -DSCOPE=all "-DPATHS=src/cli/src/add.cpp")
if(NOT plan_result EQUAL 0)
  message(FATAL_ERROR "dry run failed:\n${plan_output}")
endif()
string(REGEX MATCHALL "PLAN (G[0-9]+) " plans "${plan_output}")
string(REGEX REPLACE "PLAN (G[0-9]+) " "\\1" planned "${plans}")
if(NOT planned STREQUAL "G1;G2;G3;G4;G5;G6;G7;G8;G9;G12")
  message(FATAL_ERROR "SCOPE=all planned '${planned}':\n${plan_output}")
endif()
if(NOT plan_output MATCHES "\nTIER=1 RESULT=PLANNED REPORT=[^\n]*report\\.md\n$")
  message(FATAL_ERROR "missing the final TIER=/RESULT=/REPORT= line:\n${plan_output}")
endif()
expect("${plan_output}" "howdy_config_key_file_fuzzer -max_total_time=" "SCOPE=all fuzzers")
if(NOT EXISTS "${HOWDY_TEST_ROOT}/report.md")
  message(FATAL_ERROR "no report.md in ${HOWDY_TEST_ROOT}")
endif()

run_verify(module_output module_result -DDRY_RUN=ON -DSCOPE=module:protocol
           "-DPATHS=src/cli/src/add.cpp")
string(REGEX MATCHALL "PLAN (G[0-9]+) " module_plans "${module_output}")
string(REGEX REPLACE "PLAN (G[0-9]+) " "\\1" module_planned "${module_plans}")
if(NOT module_planned STREQUAL "G1;G4;G6;G7;G8;G9;G12")
  message(FATAL_ERROR "SCOPE=module planned '${module_planned}':\n${module_output}")
endif()
expect("${module_output}" "howdy_runtime_descriptor_message_fuzzer" "module fuzzer selection")

run_verify(bad_output bad_result -DSCOPE=everything "-DPATHS=README.md")
if(bad_result EQUAL 0)
  message(FATAL_ERROR "an unknown SCOPE must fail:\n${bad_output}")
endif()

# Options after -P never reach the script, so verify.cmake must refuse them.
execute_process(
  COMMAND "${CMAKE_COMMAND}" -P "${HOWDY_SOURCE_DIR}/cmake/verify.cmake" -DSCOPE=all
  RESULT_VARIABLE late_result
  OUTPUT_VARIABLE late_output
  ERROR_VARIABLE late_output
)
if(late_result EQUAL 0)
  message(FATAL_ERROR "-D after -P must fail:\n${late_output}")
endif()
expect("${late_output}" "before -P" "late -D option")

# Converted modules take their tier from the module graph; a Tier 1 module's TIER2_PATHS review
# as Tier 2.
file(WRITE "${HOWDY_TEST_ROOT}/graph.json" [=[{"modules":[
  {"name":"leaf","tier":1,"tier2_paths":["src/leaf/src/commit.cpp"],"deps":[]},
  {"name":"gate","tier":2,"tier2_paths":[],"deps":[]}]}]=])
foreach(case IN ITEMS "1|src/leaf/src/parse.cpp" "2|src/leaf/src/commit.cpp" "2|src/gate/src/x.cpp")
  string(REGEX REPLACE "\\|.*$" "" expected "${case}")
  string(REGEX REPLACE "^[^|]*\\|" "" path "${case}")
  run_verify(graph_output graph_result -DPRINT_TIER=ON "-DPATHS=${path}"
             "-DGRAPH=${HOWDY_TEST_ROOT}/graph.json")
  expect("${graph_output}" "TIER=${expected}\n" "graph tier for ${path}")
endforeach()
