install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

howdy_install(
 FILES "${CMAKE_CURRENT_SOURCE_DIR}/howdy"
 DESTINATION "${CMAKE_INSTALL_DATADIR}/bash-completion/completions"
 PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
)
