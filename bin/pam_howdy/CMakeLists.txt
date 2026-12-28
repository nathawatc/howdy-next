install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

# OBJECT so the pam_sm_* symbols are always linked (nothing references them).
add_library(
 pam_unsupported_entrypoints OBJECT
 unsupported_entrypoints.cpp
)
howdy_configure_common_target(pam_unsupported_entrypoints)
set_target_properties(pam_unsupported_entrypoints PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(pam_unsupported_entrypoints PRIVATE PAM::PAM)

add_library(pam_howdy MODULE main.cpp)
howdy_configure_common_target(pam_howdy)
target_link_libraries(
 pam_howdy
 PRIVATE howdy_pam pam_unsupported_entrypoints
)
target_link_options(pam_howdy PRIVATE "LINKER:--exclude-libs,ALL")
set_target_properties(pam_howdy PROPERTIES PREFIX "" OUTPUT_NAME "pam_howdy")
# PAM runs inside every authenticating process: keep vision, storage writers, the CLI, compare,
# their libraries, and the environment-driven config path (runtime_paths, config_defaults) out of
# it.
string(
 CONCAT pam_forbidden_why
 "INV-PAM-ISO-001: pam_howdy never links vision, OpenCV, the model store writers or codec, "
 "yyjson, the CLI, libcurl, OpenSSL, compare, model assets, or the environment-driven "
 "config path (runtime_paths, config_defaults)"
)
string(
 CONCAT pam_forbidden_fix
 "remove the edge named in the chain, PAM reaches models through howdy_storage_readiness "
 "and howdy_runtime_descriptors, never howdy_storage or vision"
)
howdy_check_forbidden_closure(
 pam_howdy
 RULE PAM-FORBIDDEN
 INVARIANT "${pam_forbidden_why}"
 FIX "${pam_forbidden_fix}"
 DOCS "docs/INVARIANTS.md (INV-PAM-ISO-001)"
 FORBIDDEN
  howdy_opencv PkgConfig::OPENCV5
  howdy_vision
  howdy_storage PkgConfig::YYJSON
  howdy_cli howdy_app howdy_command_catalog PkgConfig::LIBCURL PkgConfig::OPENSSL
  howdy_model_assets
  howdy_runtime_paths howdy_config_defaults
 FORBIDDEN_REGEX "^howdy_compare_"
)
howdy_install(
 TARGETS pam_howdy
 LIBRARY DESTINATION "${HOWDY_PAM_DIR}"
)

if(BUILD_TESTING)
  add_test(
   NAME pam-module-exports
   COMMAND
    "${CMAKE_COMMAND}"
    "-DNM=${CMAKE_NM}"
    "-DMODULE=$<TARGET_FILE:pam_howdy>"
    -P "${PROJECT_SOURCE_DIR}/src/pam/tests/cmake/check_module_exports.cmake"
  )
endif()
