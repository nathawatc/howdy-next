install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

add_executable(howdy_auth_helper main.cpp)
howdy_configure_common_target(howdy_auth_helper)
target_link_libraries(howdy_auth_helper PRIVATE howdy_auth_helper_core)
set_target_properties(
 howdy_auth_helper PROPERTIES OUTPUT_NAME "howdy-auth-helper"
)
if(HOWDY_INSTALL_AUTH_HELPER_SETUID)
  howdy_install(
  TARGETS howdy_auth_helper
  RUNTIME DESTINATION "${HOWDY_HELPER_DIR}"
  PERMISSIONS
   OWNER_READ OWNER_WRITE OWNER_EXECUTE SETUID
   GROUP_READ GROUP_EXECUTE
   WORLD_READ WORLD_EXECUTE
 )
else()
  howdy_install(TARGETS howdy_auth_helper RUNTIME DESTINATION "${HOWDY_HELPER_DIR}")
endif()

if(BUILD_TESTING)
  howdy_add_golden_test(
    native-howdy-auth-helper-needed-libraries
    GOLDEN golden/needed.txt
    SCRIPT "${PROJECT_SOURCE_DIR}/cmake/golden/needed_libraries.cmake"
    DEFINES "READELF=${CMAKE_READELF}" "BINARY=$<TARGET_FILE:howdy_auth_helper>"
  )
endif()
