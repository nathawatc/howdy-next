install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

# Converted modules, leaves first; each folder is one howdy_add_module() target.
foreach(module IN ITEMS base version install_paths command_catalog pam_catalog support
                        protocol runtime_paths config_schema model_assets config_file
                        storage_readiness config runtime_descriptors config_defaults
                        storage vision compare_sandbox compare_privileges compare auth_helper)
  add_subdirectory(${module})
endforeach()

add_library(
 howdy_cli_core
 STATIC
 app/src/howdy.cpp
 app/src/howdy/cli.cpp
 app/src/howdy/cli/internal.hpp
 app/src/howdy/completion.cpp
 app/src/howdy/completion/internal.hpp
 app/src/howdy_entrypoint.cpp
 app/src/production_dependencies.cpp
)
howdy_configure_native_target(howdy_cli_core)
target_link_libraries(howdy_cli_core PRIVATE howdy_support)
target_link_libraries(
 howdy_cli_core
 PUBLIC howdy_command_catalog
 PRIVATE howdy_config_schema howdy_version
)

add_library(
 howdy_cli
 STATIC
 cli/src/command_table.cpp
 cli/src/add.cpp
 cli/src/add/workflow.cpp
 cli/src/clear.cpp
 cli/src/config.cpp
 cli/src/config/edit_session.cpp
 cli/src/config/editor_process.cpp
 cli/src/config/internal.hpp
 cli/src/confirmation_prompt.cpp
 cli/src/disable.cpp
 cli/src/download_models.cpp
 cli/src/list.cpp
 cli/src/privilege_drop.cpp
 cli/src/remove.cpp
 cli/src/set.cpp
 cli/src/snapshot.cpp
 cli/src/snapshot/workflow.cpp
 cli/src/test.cpp
 cli/src/test/gui_probe.cpp
 cli/src/test/preview_renderer.cpp
 cli/src/test/preview_session.cpp
 cli/src/test/workflow.cpp
)
howdy_configure_native_target(howdy_cli)
target_link_libraries(howdy_cli PRIVATE howdy_support)
target_link_libraries(
 howdy_cli
 PUBLIC howdy_command_catalog
 PRIVATE
  PkgConfig::LIBCURL
  howdy_opencv
  howdy_config
  howdy_config_defaults
  howdy_vision
  howdy_storage
  howdy_runtime_paths
  PkgConfig::OPENSSL
)


if(BUILD_TESTING)
  function(howdy_add_native_test target test_name)
    add_executable(${target} ${ARGN})
    howdy_configure_native_test_target(${target})
    add_test(NAME ${test_name} COMMAND ${target})
  endfunction()

  set(native_test_modules
      base command_catalog config_file app auth_helper compare config
      storage vision cli protocol runtime_paths config_schema model_assets support
      storage_readiness compare_sandbox compare_privileges)
  foreach(module IN LISTS native_test_modules)
    add_subdirectory(${module}/tests)
  endforeach()
endif()


# app dispatches commands and cli implements them; only bin/howdy links both (INV-APP-001).
string(CONCAT app_cli_why "INV-APP-001: app and cli never depend on each other; the command "
                          "contract lives in command_catalog and bin/howdy composes them")
howdy_check_forbidden_closure(
  howdy_cli RULE LAYER INVARIANT "${app_cli_why}" DOCS "docs/INVARIANTS.md (INV-APP-001)"
  FIX "move what cli needs from app into command_catalog" FORBIDDEN howdy_cli_core
)
# Shared reporting for capture results lives in vision; the compare process is not a library cli
# may link (INV-CLI-001).
howdy_check_forbidden_closure(
  howdy_cli RULE LAYER
  INVARIANT "INV-CLI-001: the CLI never links the compare process's libraries"
  FIX "move the shared piece down into vision or support" DOCS "docs/INVARIANTS.md (INV-CLI-001)"
  FORBIDDEN_REGEX "^howdy_compare_"
)
howdy_check_forbidden_closure(
  howdy_cli_core RULE LAYER INVARIANT "${app_cli_why}" DOCS "docs/INVARIANTS.md (INV-APP-001)"
  FIX "take the command entrypoints through CommandMains instead of linking cli"
  FORBIDDEN howdy_cli
)

howdy_install_destination(D "${HOWDY_CONFIG_DIR}")
howdy_install_destination(D "${HOWDY_USER_MODELS_DIR}")
howdy_install_destination(F "${HOWDY_CONFIG_PATH}")
configure_file(
 "${PROJECT_SOURCE_DIR}/cmake/install_config.cmake.in"
 "${PROJECT_BINARY_DIR}/cmake_install_config.cmake"
 @ONLY
)
install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_config.cmake")
howdy_install(DIRECTORY DESTINATION "${HOWDY_MODELS_DIR}")

add_subdirectory(pam)
