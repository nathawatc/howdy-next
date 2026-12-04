install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

add_executable(howdy main.cpp)
howdy_configure_common_target(howdy)
target_link_libraries(howdy PRIVATE howdy_cli howdy_app)
howdy_install(TARGETS howdy RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
