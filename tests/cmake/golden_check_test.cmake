cmake_minimum_required(VERSION 3.31)

# Runs cmake/golden_check.cmake against each outcome class: match, drift, missing golden, failing
# or empty generator, superset add/remove, and HOWDY_UPDATE_GOLDENS rewrites.
foreach(required IN ITEMS HOWDY_SOURCE_DIR HOWDY_TEST_ROOT)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "golden_check_test.cmake: ${required} is required")
  endif()
endforeach()
file(REMOVE_RECURSE "${HOWDY_TEST_ROOT}")
file(MAKE_DIRECTORY "${HOWDY_TEST_ROOT}")

set(generator "${HOWDY_TEST_ROOT}/generator.cmake")
file(WRITE "${generator}" [=[set(GOLDEN_OUTPUT "${FIXTURE_TEXT}")]=])

# run_case(<name> GOLDEN_TEXT <text>|NO_GOLDEN OUTPUT_TEXT <text> [SUPERSET] [UPDATE]
#          [COMMAND <argv...>] [EXPECT_FAILURE <fragment>...] [EXPECT_GOLDEN <text>])
function(run_case name)
  cmake_parse_arguments(
    PARSE_ARGV 1 arg "NO_GOLDEN;SUPERSET;UPDATE" "GOLDEN_TEXT;OUTPUT_TEXT;EXPECT_GOLDEN"
    "COMMAND;EXPECT_FAILURE"
  )
  set(case_dir "${HOWDY_TEST_ROOT}/${name}")
  file(MAKE_DIRECTORY "${case_dir}")
  set(golden "${case_dir}/golden.txt")
  if(NOT arg_NO_GOLDEN)
    file(WRITE "${golden}" "${arg_GOLDEN_TEXT}")
  endif()
  set(mode EXACT)
  if(arg_SUPERSET)
    set(mode SUPERSET)
  endif()
  if(DEFINED arg_COMMAND)
    # Escape the list so the whole argv stays one -D argument when generator_args expands.
    string(REPLACE ";" "\\;" command_text "${arg_COMMAND}")
    set(generator_args "-DGOLDEN_COMMAND=${command_text}")
  else()
    set(generator_args "-DGOLDEN_SCRIPT=${generator}" "-DFIXTURE_TEXT=${arg_OUTPUT_TEXT}")
  endif()
  set(env_args --unset=HOWDY_UPDATE_GOLDENS)
  if(arg_UPDATE)
    set(env_args HOWDY_UPDATE_GOLDENS=1)
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env ${env_args}
            "${CMAKE_COMMAND}" "-DGOLDEN_NAME=${name}" "-DGOLDEN_FILE=${golden}"
            "-DGOLDEN_ACTUAL=${case_dir}/actual.txt" "-DGOLDEN_MODE=${mode}"
            "-DGOLDEN_BUILD_DIR=${case_dir}" ${generator_args}
            -P "${HOWDY_SOURCE_DIR}/cmake/golden_check.cmake"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  set(combined "${output}\n${error}")
  if(DEFINED arg_EXPECT_FAILURE)
    if(result EQUAL 0)
      message(FATAL_ERROR "Case ${name}: expected failure:\n${combined}")
    endif()
    foreach(fragment IN LISTS arg_EXPECT_FAILURE)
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
  elseif(NOT result EQUAL 0)
    message(FATAL_ERROR "Case ${name}: expected success, got ${result}:\n${combined}")
  endif()
  if(DEFINED arg_EXPECT_GOLDEN)
    file(READ "${golden}" golden_text)
    if(NOT golden_text STREQUAL arg_EXPECT_GOLDEN)
      message(FATAL_ERROR "Case ${name}: golden is '${golden_text}', want '${arg_EXPECT_GOLDEN}'")
    endif()
  endif()
endfunction()

run_case(match GOLDEN_TEXT "a\nb\n" OUTPUT_TEXT "a\nb")
run_case(drift GOLDEN_TEXT "a\nb\nc\n" OUTPUT_TEXT "a\nx\nc\n"
         EXPECT_FAILURE "HOWDY-GOLDEN " "golden.txt:2:" "HOWDY_UPDATE_GOLDENS=1 ctest")
run_case(drift-length GOLDEN_TEXT "a\n" OUTPUT_TEXT "a\nb\n" EXPECT_FAILURE "golden.txt:2:")
run_case(missing NO_GOLDEN OUTPUT_TEXT "a\n" EXPECT_FAILURE "HOWDY-GOLDEN-MISSING")
run_case(empty GOLDEN_TEXT "a\n" OUTPUT_TEXT "\n\n" EXPECT_FAILURE "HOWDY-GOLDEN-GENERATOR")
run_case(command-failure GOLDEN_TEXT "a\n" COMMAND "${CMAKE_COMMAND}" -E false
         EXPECT_FAILURE "HOWDY-GOLDEN-GENERATOR")
run_case(command-output GOLDEN_TEXT "a b\n" COMMAND "${CMAKE_COMMAND}" -E echo "a b")
run_case(superset-added SUPERSET GOLDEN_TEXT "a\nc\n" OUTPUT_TEXT "a\nb\nc\n")
run_case(superset-removed SUPERSET GOLDEN_TEXT "a\nb\nc\n" OUTPUT_TEXT "a\nc\n"
         EXPECT_FAILURE "lost committed entries" "golden.txt:2:")
run_case(update UPDATE GOLDEN_TEXT "old\n" OUTPUT_TEXT "new" EXPECT_GOLDEN "new\n")
run_case(update-missing UPDATE NO_GOLDEN OUTPUT_TEXT "new\n" EXPECT_GOLDEN "new\n")
