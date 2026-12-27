# Apply timeout defaults and validate final skip properties, including nested registrations.
function(howdy_set_test_timeouts)
  set(howdy_default_timeout 30)
  if(NOT "${HOWDY_SANITIZE}" STREQUAL "")
    # Instrumented builds run several times slower.
    set(howdy_default_timeout 120)
  endif()
  set(howdy_pending_directories "${CMAKE_CURRENT_SOURCE_DIR}")
  while(howdy_pending_directories)
    list(POP_FRONT howdy_pending_directories howdy_directory)
    get_property(howdy_subdirectories DIRECTORY "${howdy_directory}" PROPERTY SUBDIRECTORIES)
    list(APPEND howdy_pending_directories ${howdy_subdirectories})
    get_property(HOWDY_DIRECTORY_TESTS DIRECTORY "${howdy_directory}" PROPERTY TESTS)
    foreach(howdy_test IN LISTS HOWDY_DIRECTORY_TESTS)
      get_property(has_regex TEST "${howdy_test}" DIRECTORY "${howdy_directory}"
                   PROPERTY SKIP_REGULAR_EXPRESSION SET)
      get_property(has_code TEST "${howdy_test}" DIRECTORY "${howdy_directory}"
                   PROPERTY SKIP_RETURN_CODE SET)
      get_test_property("${howdy_test}" SKIP_RETURN_CODE DIRECTORY "${howdy_directory}" code)
      if(has_regex OR (has_code AND NOT "${code}" STREQUAL "77"))
        message(FATAL_ERROR "INV-TEST-002: ${howdy_test} may only use SKIP_RETURN_CODE 77; "
                            "SKIP_REGULAR_EXPRESSION is forbidden")
      endif()
      # INV-TEST-002: CTest honors a registered exit 77 before applying failure patterns.
      set_property(TEST "${howdy_test}" DIRECTORY "${howdy_directory}" APPEND PROPERTY
                   FAIL_REGULAR_EXPRESSION "SKIP:" " skipped:" "FAIL: cannot skip")
      get_test_property(
        ${howdy_test} TIMEOUT DIRECTORY "${howdy_directory}" howdy_test_timeout
      )
      if(howdy_test_timeout STREQUAL "NOTFOUND")
        set_tests_properties(
          ${howdy_test} DIRECTORY "${howdy_directory}"
          PROPERTIES TIMEOUT ${howdy_default_timeout}
        )
      endif()
    endforeach()
  endwhile()
endfunction()
