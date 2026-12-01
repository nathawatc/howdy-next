cmake_minimum_required(VERSION 3.31)

function(check_trace table diagram)
  file(STRINGS "${TRACE_DIR}/${table}.txt" trace)
  file(STRINGS "${SOURCE_DIR}/${diagram}" required REGEX " : (rollback|fail closed)$")
  if(NOT required)
    message(FATAL_ERROR "No rollback or fail-closed transitions in ${diagram}")
  endif()

  foreach(edge IN LISTS required)
    string(REGEX MATCH "^ +([A-Za-z]+) --> ([A-Za-z]+) : " parsed "${edge}")
    if(NOT parsed OR NOT "${table}\t${CMAKE_MATCH_1}\t${CMAKE_MATCH_2}" IN_LIST trace)
      message(FATAL_ERROR "${table} did not trace required edge: ${edge}")
    endif()
  endforeach()
endfunction()

check_trace(config_write src/config/tests/golden/config_write_states.mmd)
check_trace(storage_transaction src/storage/tests/golden/transaction_states.mmd)

if(CHECK_COMPARE_TRACE)
  check_trace(compare_hardening src/compare/tests/golden/compare_hardening.mmd)
endif()

check_trace(pam_auth_flow src/pam/tests/golden/pam_auth_flow.mmd)
check_trace(pam_child_lifecycle src/pam/tests/golden/pam_child_lifecycle.mmd)
