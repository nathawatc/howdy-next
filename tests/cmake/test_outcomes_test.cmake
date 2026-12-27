cmake_minimum_required(VERSION 3.31)

foreach(required IN ITEMS HOWDY_SOURCE_DIR HOWDY_TEST_ROOT PROBE DOCS_TEST)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "Missing test outcome fixture variable: ${required}")
  endif()
endforeach()

function(configure_fixture name)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --fresh -S "${CMAKE_CURRENT_LIST_DIR}/timeout_defaults_fixture"
            -B "${HOWDY_TEST_ROOT}/${name}" "-DHOWDY_SOURCE_DIR=${HOWDY_SOURCE_DIR}"
            "-DPROBE=${PROBE}" "-DDOCS_TEST=${DOCS_TEST}" ${ARGN}
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
  if(name STREQUAL "valid")
    if(NOT status STREQUAL "0")
      message(FATAL_ERROR "Valid fixture failed: ${output}")
    endif()
  elseif(NOT status STREQUAL "1" OR NOT output MATCHES "INV-TEST-002: skip")
    message(FATAL_ERROR "Expected INV-TEST-002 rejection for ${name}: ${output}")
  endif()
endfunction()

configure_fixture(zero -DBAD_PROPERTY=SKIP_RETURN_CODE -DBAD_VALUE=0)
configure_fixture(wrong -DBAD_PROPERTY=SKIP_RETURN_CODE -DBAD_VALUE=76)
configure_fixture(empty -DBAD_PROPERTY=SKIP_RETURN_CODE -DBAD_VALUE=)
configure_fixture(regex -DBAD_PROPERTY=SKIP_REGULAR_EXPRESSION -DBAD_VALUE=SKIP)
configure_fixture(valid)

# Keep intentional failures in an isolated CTest project, never in the outer CI summary.
function(expect_outcome mode status failures skipped marker)
  set(report "${HOWDY_TEST_ROOT}/${mode}.xml")
  file(REMOVE "${report}")
  execute_process(
    COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${HOWDY_TEST_ROOT}/valid" -C Debug
            --no-tests=error -R "^${mode}$" --output-junit "${report}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
  if(NOT result STREQUAL status)
    message(FATAL_ERROR "Unexpected CTest result ${result} for ${mode}: ${output}")
  endif()
  file(READ "${report}" junit)
  foreach(field IN ITEMS "tests=\"1\"" "failures=\"${failures}\""
                         "skipped=\"${skipped}\"" "${marker}")
    string(FIND "${junit}" "${field}" position)
    if(position EQUAL -1)
      message(FATAL_ERROR "${mode}: missing ${field} in ${junit}")
    endif()
  endforeach()
endfunction()

expect_outcome(pass 0 0 0 "status=\"run\"")
expect_outcome(skip 0 0 1 "SKIP: fixture prerequisite unavailable")
expect_outcome(fail 8 1 0 "<failure")
expect_outcome(failure-first 8 1 0 "FAIL: cannot skip")
expect_outcome(empty-reason 8 1 0 "FAIL: cannot skip")
expect_outcome(swallowed 8 1 0 "SKIP: discarded prerequisite")
expect_outcome(swallowed-failure 8 1 0 "FAIL: cannot skip")
expect_outcome(unregistered 8 1 0 "SKIP: fixture prerequisite unavailable")
expect_outcome(legacy 8 1 0 "verification skipped: unavailable")
expect_outcome(existing-rule 8 1 0 "fixture failure")
expect_outcome(render-pass 0 0 0 "warning")
expect_outcome(render-missing 0 0 1 "SKIP: neither mandoc nor groff")
expect_outcome(render-stderr 8 1 0 "did not render HOWDY(1) on stdout")
expect_outcome(render-wrong-page 8 1 0 "did not render HOWDY.INI(5) on stdout")
expect_outcome(render-empty-last 8 1 0 "did not render PAM_HOWDY(8) on stdout")
expect_outcome(render-77 8 1 0 "with status 77")
expect_outcome(render-127 8 1 0 "with status 127")
