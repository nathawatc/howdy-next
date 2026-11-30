# Golden generator (SCRIPT for howdy_add_golden_test): the dynamic symbols pam_howdy defines.
# Inputs: NM, MODULE. Sets GOLDEN_OUTPUT to the sorted symbol names, version suffixes stripped.
if(NOT DEFINED NM OR NM STREQUAL "")
  message(FATAL_ERROR "CMake did not provide an nm tool")
endif()
if(NOT DEFINED MODULE OR NOT EXISTS "${MODULE}")
  message(FATAL_ERROR "PAM module does not exist: ${MODULE}")
endif()

execute_process(
 COMMAND "${NM}" -D --defined-only --format=posix "${MODULE}"
 RESULT_VARIABLE nm_result
 OUTPUT_VARIABLE nm_output
 ERROR_VARIABLE nm_error
)
if(NOT nm_result EQUAL 0)
  message(FATAL_ERROR "Failed to inspect PAM module exports: ${nm_error}")
endif()

set(exports)
string(REPLACE "\n" ";" nm_lines "${nm_output}")
foreach(line IN LISTS nm_lines)
  if(line MATCHES "^([^ \t]+)[ \t]")
    string(REGEX REPLACE "@.*$" "" symbol "${CMAKE_MATCH_1}")
    list(APPEND exports "${symbol}")
  endif()
endforeach()
list(REMOVE_DUPLICATES exports)
list(SORT exports)

set(GOLDEN_OUTPUT "")
foreach(symbol IN LISTS exports)
  string(APPEND GOLDEN_OUTPUT "${symbol}\n")
endforeach()
