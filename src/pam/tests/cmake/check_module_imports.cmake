if(NOT DEFINED NM OR NM STREQUAL "")
  message(FATAL_ERROR "CMake did not provide an nm tool")
endif()
if(NOT DEFINED MODULE OR NOT EXISTS "${MODULE}")
  message(FATAL_ERROR "PAM module does not exist: ${MODULE}")
endif()

execute_process(
 COMMAND "${NM}" -D --undefined-only --format=posix "${MODULE}"
 RESULT_VARIABLE undefined_result
 OUTPUT_VARIABLE undefined_output
 ERROR_VARIABLE undefined_error
)
if(NOT undefined_result EQUAL 0)
  message(FATAL_ERROR "Failed to inspect PAM module imports: ${undefined_error}")
endif()
if(undefined_output MATCHES "(^|\n)(openlog|closelog)(@[^ \t]*)?[ \t]")
  message(FATAL_ERROR "PAM module must not import openlog or closelog")
endif()
