install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

# Converted modules, leaves first; each folder is one howdy_add_module() target.
foreach(module IN ITEMS base version install_paths command_catalog pam_catalog support
                        protocol runtime_paths config_schema model_assets config_file
                        storage_readiness config runtime_descriptors config_defaults)
  add_subdirectory(${module})
endforeach()

add_library(
 howdy_vision_core
 STATIC
 vision/src/face_detection.cpp
 vision/src/face_encoding.cpp
 vision/src/video_capture.cpp
)
howdy_configure_native_target(howdy_vision_core)
target_link_libraries(howdy_vision_core PRIVATE howdy_support)
target_link_libraries(howdy_vision_core PUBLIC howdy_opencv
                      howdy_config_schema)

add_library(howdy_frame_processing STATIC vision/src/frame_processing.cpp)
howdy_configure_native_target(howdy_frame_processing)
target_link_libraries(howdy_frame_processing PUBLIC howdy_opencv
                      howdy_config_schema)

add_library(howdy_preview_engine STATIC vision/src/preview_engine.cpp)
howdy_configure_native_target(howdy_preview_engine)
target_link_libraries(
 howdy_preview_engine
 PUBLIC howdy_opencv
 PRIVATE howdy_frame_processing
)


add_library(howdy_user_model_codec STATIC
 storage/src/user_model_codec.cpp
 storage/src/user_model_codec/internal.hpp
 storage/src/user_model_codec/parsing.cpp
)
howdy_configure_native_target(howdy_user_model_codec)
target_link_libraries(howdy_user_model_codec PRIVATE PkgConfig::YYJSON)

add_library(
 howdy_face_model STATIC vision/src/face_model.cpp vision/src/face_model/environment.cpp
)
howdy_configure_native_target(howdy_face_model)
target_link_libraries(
 howdy_face_model
 PUBLIC howdy_opencv howdy_config_schema
 PRIVATE howdy_runtime_paths howdy_model_assets howdy_vision_core
)

add_library(
 howdy_user_models
 STATIC
 storage/src/user_model_store.cpp
 storage/src/user_model_store/internal.hpp
 storage/src/user_model_store/mutations.cpp
 storage/src/user_model_store/transaction.cpp
 storage/src/user_models.cpp
)
howdy_configure_native_target(howdy_user_models)
target_link_libraries(howdy_user_models PRIVATE howdy_support)
target_include_directories(
  howdy_user_models PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/storage/testing/include"
)
target_link_libraries(
 howdy_user_models
 PUBLIC howdy_storage_readiness
 PRIVATE howdy_runtime_paths howdy_user_model_codec
)

# MakeUserModelStoreWithFaults: stores with fault hooks, linked only by tests.
add_library(howdy_storage_testing STATIC storage/testing/src/user_model_store_faults.cpp)
howdy_configure_native_target(howdy_storage_testing)
target_include_directories(
  howdy_storage_testing PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/storage/testing/include"
)
target_link_libraries(howdy_storage_testing PUBLIC howdy_user_models)

add_library(howdy_compare_args STATIC compare/src/args.cpp)
howdy_configure_native_target(howdy_compare_args)

add_library(howdy_compare_logic STATIC compare/src/logic.cpp)
howdy_configure_native_target(howdy_compare_logic)
target_link_libraries(howdy_compare_logic PUBLIC howdy_opencv)

add_library(howdy_compare_engine STATIC compare/src/engine.cpp)
howdy_configure_native_target(howdy_compare_engine)
target_link_libraries(
 howdy_compare_engine
 PUBLIC
  howdy_opencv
  howdy_config_schema
 PRIVATE
  howdy_frame_processing
)

add_library(
 howdy_compare_capture_session STATIC
 compare/src/capture_session.cpp
)
howdy_configure_native_target(howdy_compare_capture_session)
target_link_libraries(
 howdy_compare_capture_session
 PUBLIC howdy_opencv
 PRIVATE howdy_vision_core
)

add_library(
 howdy_compare_privileges STATIC
 compare/src/privileges.cpp
 compare/src/privileges/internal.hpp
 compare/src/privileges/operations.cpp
 compare/src/privileges/verification.cpp
)
howdy_configure_native_target(howdy_compare_privileges)
target_link_libraries(howdy_compare_privileges PRIVATE howdy_support)

add_library(
 howdy_compare_sandbox STATIC
 compare/src/sandbox.cpp
 compare/src/sandbox/seccomp.cpp
)
howdy_configure_native_target(howdy_compare_sandbox)
target_link_libraries(howdy_compare_sandbox PRIVATE howdy_support)

add_library(howdy_compare_processing STATIC compare/src/processing.cpp)
howdy_configure_native_target(howdy_compare_processing)
target_link_libraries(howdy_compare_processing PUBLIC howdy_opencv PRIVATE
                      Threads::Threads)

add_library(
 howdy_compare_entrypoint STATIC
 compare/src/entrypoint.cpp
 compare/src/entrypoint/descriptors.cpp
 compare/src/entrypoint/internal.hpp
 compare/src/entrypoint/reporting.cpp
)
howdy_configure_native_target(howdy_compare_entrypoint)
target_link_libraries(howdy_compare_entrypoint PRIVATE howdy_support)
target_link_libraries(
 howdy_compare_entrypoint
 PRIVATE
  howdy_config
  howdy_compare_args
  howdy_compare_processing
  howdy_compare_privileges
  howdy_compare_sandbox
  howdy_compare_capture_session
  howdy_face_model
  howdy_user_models
  howdy_compare_engine
  howdy_compare_logic
)


add_library(howdy_auth_helper_core STATIC auth_helper/src/command.cpp)
howdy_configure_native_target(howdy_auth_helper_core)
target_link_libraries(howdy_auth_helper_core PRIVATE howdy_support)
target_link_libraries(
 howdy_auth_helper_core
 PUBLIC howdy_runtime_descriptors
 PRIVATE howdy_runtime_paths howdy_protocol
)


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
  howdy_face_model
  howdy_user_models
  howdy_runtime_paths
  howdy_vision_core
  howdy_preview_engine
  howdy_frame_processing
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
      storage_readiness)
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
