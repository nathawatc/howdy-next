install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

# OBJECT so the pam_sm_* symbols are always linked (nothing references them).
add_library(
 pam_unsupported_entrypoints OBJECT
 unsupported_entrypoints.cpp
)
howdy_configure_pam_target(pam_unsupported_entrypoints)
target_link_libraries(pam_unsupported_entrypoints PRIVATE PAM::PAM)

add_library(pam_howdy MODULE main.cpp)
howdy_configure_pam_target(pam_howdy)
target_link_libraries(
 pam_howdy
 PRIVATE pam_production_entrypoint pam_unsupported_entrypoints
         pam_explicit_config_path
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
 "remove the edge named in the chain, PAM reaches models through howdy_user_model_readiness "
 "and howdy_runtime_descriptors, never howdy_user_models or vision"
)
howdy_check_forbidden_closure(
 pam_howdy
 RULE PAM-FORBIDDEN
 INVARIANT "${pam_forbidden_why}"
 FIX "${pam_forbidden_fix}"
 DOCS "src/pam/AGENTS.md"
 FORBIDDEN
  howdy_opencv PkgConfig::OPENCV5
  howdy_vision_core howdy_frame_processing howdy_preview_engine howdy_face_model
  howdy_test_preview
  howdy_user_models howdy_user_model_codec PkgConfig::YYJSON
  howdy_cli howdy_cli_core howdy_command_catalog PkgConfig::LIBCURL PkgConfig::OPENSSL
  howdy_model_file
  howdy_runtime_paths howdy_config_defaults
 FORBIDDEN_REGEX "^howdy_compare_" "_testing$"
)
howdy_install(
 TARGETS pam_howdy
 LIBRARY DESTINATION "${HOWDY_PAM_DIR}"
)

if(BUILD_TESTING)
  howdy_add_golden_test(
   pam-module-exports
   GOLDEN golden/exports.txt
   SCRIPT "${PROJECT_SOURCE_DIR}/src/pam/tests/cmake/module_exports.cmake"
   DEFINES "NM=${CMAKE_NM}" "MODULE=$<TARGET_FILE:pam_howdy>"
  )
  add_test(
   NAME pam-module-imports
   COMMAND
    "${CMAKE_COMMAND}"
    "-DNM=${CMAKE_NM}"
    "-DMODULE=$<TARGET_FILE:pam_howdy>"
    -P "${PROJECT_SOURCE_DIR}/src/pam/tests/cmake/check_module_imports.cmake"
  )
  howdy_add_golden_test(
   pam-module-needed-libraries
   GOLDEN golden/needed.txt
   SCRIPT "${PROJECT_SOURCE_DIR}/cmake/golden/needed_libraries.cmake"
   DEFINES "READELF=${CMAKE_READELF}" "BINARY=$<TARGET_FILE:pam_howdy>"
  )
endif()
