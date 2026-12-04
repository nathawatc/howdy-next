install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

add_executable(howdy_compare main.cpp)
howdy_configure_common_target(howdy_compare)
target_link_libraries(howdy_compare PRIVATE howdy_compare_core)
set_target_properties(howdy_compare PROPERTIES OUTPUT_NAME "howdy-compare")
howdy_install(
 TARGETS howdy_compare
 RUNTIME DESTINATION "${HOWDY_HELPER_DIR}"
)
