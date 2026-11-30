cmake_minimum_required(VERSION 3.31)

# Runs one golden generator and compares its output with the committed golden file. Registered by
# howdy_add_golden_test() (cmake/howdy_golden.cmake), which documents the arguments:
#   GOLDEN_NAME, GOLDEN_FILE, GOLDEN_ACTUAL, GOLDEN_MODE (EXACT|SUPERSET), GOLDEN_BUILD_DIR, and
#   either GOLDEN_COMMAND (stdout is the output) or GOLDEN_SCRIPT (sets GOLDEN_OUTPUT).
# HOWDY_UPDATE_GOLDENS=1 in the environment rewrites GOLDEN_FILE instead of comparing.

# Prints a failure in the repository's actionable format and exits with status 1. The fix text is
# ARGN joined, so it must not contain ';'.
function(golden_fail rule location what)
  string(JOIN "" fix ${ARGN})
  message(
    NOTICE
    "HOWDY-${rule} ${location}: ${what}\n"
    "  why:  INV-GOLDEN-001: reviewed OS-facing artifacts change only through a committed "
    "golden diff\n"
    "  fix:  ${fix}\n"
    "  docs: AGENTS.md#golden-artifacts"
  )
  cmake_language(EXIT 1)
endfunction()

foreach(required IN ITEMS GOLDEN_NAME GOLDEN_FILE GOLDEN_ACTUAL GOLDEN_MODE GOLDEN_BUILD_DIR)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "golden_check.cmake: ${required} is required")
  endif()
endforeach()
if(NOT GOLDEN_MODE MATCHES "^(EXACT|SUPERSET)$")
  message(FATAL_ERROR "golden_check.cmake: unsupported GOLDEN_MODE '${GOLDEN_MODE}'")
endif()
if(DEFINED GOLDEN_COMMAND AND DEFINED GOLDEN_SCRIPT)
  message(FATAL_ERROR "golden_check.cmake: set only one of GOLDEN_COMMAND or GOLDEN_SCRIPT")
endif()

set(update_hint
    "HOWDY_UPDATE_GOLDENS=1 ctest --test-dir ${GOLDEN_BUILD_DIR} -R '^${GOLDEN_NAME}$'")

set(GOLDEN_OUTPUT "")
if(DEFINED GOLDEN_COMMAND AND NOT GOLDEN_COMMAND STREQUAL "")
  execute_process(
    COMMAND ${GOLDEN_COMMAND}
    RESULT_VARIABLE generator_result
    OUTPUT_VARIABLE GOLDEN_OUTPUT
    ERROR_VARIABLE generator_error
  )
  if(NOT generator_result EQUAL 0)
    golden_fail(
      GOLDEN-GENERATOR "${GOLDEN_FILE}:1"
      "generator for ${GOLDEN_NAME} failed (${generator_result}): ${generator_error}"
      "fix the generator error above, the golden was not compared"
    )
  endif()
elseif(DEFINED GOLDEN_SCRIPT AND NOT GOLDEN_SCRIPT STREQUAL "")
  include("${GOLDEN_SCRIPT}")
else()
  message(FATAL_ERROR "golden_check.cmake: GOLDEN_COMMAND or GOLDEN_SCRIPT is required")
endif()

string(REGEX REPLACE "\n+$" "" GOLDEN_OUTPUT "${GOLDEN_OUTPUT}")
if(GOLDEN_OUTPUT STREQUAL "")
  golden_fail(
    GOLDEN-GENERATOR "${GOLDEN_FILE}:1" "generator for ${GOLDEN_NAME} produced no output"
    "fix the generator, an empty artifact cannot be reviewed"
  )
endif()
string(APPEND GOLDEN_OUTPUT "\n")
file(WRITE "${GOLDEN_ACTUAL}" "${GOLDEN_OUTPUT}")

if("$ENV{HOWDY_UPDATE_GOLDENS}" STREQUAL "1")
  file(WRITE "${GOLDEN_FILE}" "${GOLDEN_OUTPUT}")
  message(STATUS "Updated golden ${GOLDEN_FILE}; review and commit the diff")
  return()
endif()

if(NOT EXISTS "${GOLDEN_FILE}")
  golden_fail(
    GOLDEN-MISSING "${GOLDEN_FILE}:1" "no committed golden for ${GOLDEN_NAME}"
    "create it with ${update_hint}, review it, and commit ${GOLDEN_FILE}"
  )
endif()
file(READ "${GOLDEN_FILE}" golden_text)
if(golden_text STREQUAL GOLDEN_OUTPUT)
  return()
endif()

string(REGEX REPLACE "\n$" "" golden_body "${golden_text}")
string(REGEX REPLACE "\n$" "" actual_body "${GOLDEN_OUTPUT}")
string(REPLACE "\n" ";" golden_lines "${golden_body}")
string(REPLACE "\n" ";" actual_lines "${actual_body}")

if(GOLDEN_MODE STREQUAL "SUPERSET")
  set(missing)
  set(line_number 0)
  set(first_missing_line 0)
  foreach(line IN LISTS golden_lines)
    math(EXPR line_number "${line_number} + 1")
    if(NOT line IN_LIST actual_lines)
      list(APPEND missing "${line}")
      if(first_missing_line EQUAL 0)
        set(first_missing_line ${line_number})
      endif()
    endif()
  endforeach()
  if(NOT missing)
    set(added ${actual_lines})
    list(REMOVE_ITEM added ${golden_lines})
    list(LENGTH added added_count)
    message(
      STATUS
      "${GOLDEN_NAME}: ${added_count} entries not yet in ${GOLDEN_FILE}; record them with "
      "${update_hint}"
    )
    return()
  endif()
  string(JOIN "\n    " missing_text ${missing})
  golden_fail(
    GOLDEN "${GOLDEN_FILE}:${first_missing_line}"
    "${GOLDEN_NAME} lost committed entries:\n    ${missing_text}\n"
    "if intended: ${update_hint} and commit ${GOLDEN_FILE} (Tier 2 review reviews this "
    "diff), otherwise restore the removed entries"
  )
endif()

set(first_difference 0)
list(LENGTH golden_lines golden_count)
list(LENGTH actual_lines actual_count)
set(line_count ${golden_count})
if(actual_count GREATER line_count)
  set(line_count ${actual_count})
endif()
foreach(index RANGE 1 ${line_count})
  math(EXPR list_index "${index} - 1")
  set(golden_line "<end of file>")
  set(actual_line "<end of file>")
  if(list_index LESS golden_count)
    list(GET golden_lines ${list_index} golden_line)
  endif()
  if(list_index LESS actual_count)
    list(GET actual_lines ${list_index} actual_line)
  endif()
  if(NOT golden_line STREQUAL actual_line)
    set(first_difference ${index})
    break()
  endif()
endforeach()

find_program(GOLDEN_DIFF diff)
if(GOLDEN_DIFF)
  execute_process(
    COMMAND "${GOLDEN_DIFF}" -u "${GOLDEN_FILE}" "${GOLDEN_ACTUAL}"
    OUTPUT_VARIABLE diff_text
  )
  message(NOTICE "${diff_text}")
else()
  message(NOTICE "Expected (${GOLDEN_FILE}):\n${golden_text}\nActual:\n${GOLDEN_OUTPUT}")
endif()
golden_fail(
  GOLDEN "${GOLDEN_FILE}:${first_difference}"
  "${GOLDEN_NAME} output differs from the committed golden (diff above)"
  "if intended: ${update_hint} and commit ${GOLDEN_FILE} (Tier 2 review reviews this diff), "
  "otherwise revert the change that altered it"
)
