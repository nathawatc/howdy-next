install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

add_executable(howdy_auth_helper main.cpp)
howdy_configure_common_target(howdy_auth_helper)
target_link_libraries(howdy_auth_helper PRIVATE howdy_auth_helper_core)
set_target_properties(
 howdy_auth_helper PROPERTIES OUTPUT_NAME "howdy-auth-helper"
)
# howdy-auth-helper can be installed setuid-root: keep parsers, vision, CLI, PAM, and compare out
# of its link closure.
string(
 CONCAT auth_helper_forbidden_why
 "INV-AUTH-001: howdy-auth-helper never links vision, OpenCV, config/model parsers, CLI, PAM, "
 "libcurl, OpenSSL, model assets, or compare"
)
string(
 CONCAT auth_helper_forbidden_fix
 "remove the edge named in the chain; howdy-auth-helper only opens validated descriptors through "
 "howdy_runtime_descriptors"
)
howdy_check_forbidden_closure(
 howdy_auth_helper
 RULE AUTH-HELPER-FORBIDDEN
 INVARIANT "${auth_helper_forbidden_why}"
 FIX "${auth_helper_forbidden_fix}"
 DOCS "docs/INVARIANTS.md (INV-AUTH-001)"
 FORBIDDEN
  howdy_opencv PkgConfig::OPENCV5
  howdy_vision
  howdy_storage PkgConfig::YYJSON
  howdy_config PkgConfig::INIREADER howdy_config_defaults
  howdy_cli howdy_app howdy_command_catalog PkgConfig::LIBCURL PkgConfig::OPENSSL
  howdy_model_assets
  howdy_pam PAM::PAM PkgConfig::LIBEVDEV
 FORBIDDEN_REGEX "^howdy_compare_"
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
