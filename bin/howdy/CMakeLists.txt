install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

add_executable(howdy main.cpp)
howdy_configure_native_target(howdy)
target_link_libraries(howdy PRIVATE howdy_cli howdy_cli_core)
howdy_install(TARGETS howdy RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

if(BUILD_TESTING)
  howdy_add_golden_test(
    native-howdy-needed-libraries
    GOLDEN golden/needed.txt
    SCRIPT "${PROJECT_SOURCE_DIR}/cmake/golden/needed_libraries.cmake"
    DEFINES "READELF=${CMAKE_READELF}" "BINARY=$<TARGET_FILE:howdy>"
  )
endif()
