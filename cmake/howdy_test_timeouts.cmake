# Gives every test without its own TIMEOUT the default, in the calling directory and every
# directory below it.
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
