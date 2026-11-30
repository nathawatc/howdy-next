install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")
add_subdirectory(po)

# Runtime config must only be loaded from the explicit path inside PAM.
add_library(pam_explicit_config_path INTERFACE)
target_compile_definitions(
 pam_explicit_config_path INTERFACE HOWDY_RUNTIME_CONFIG_EXPLICIT_PATH_ONLY
)

add_library(pam_options STATIC src/module/pam_options.cpp)
howdy_configure_pam_target(pam_options)
target_link_libraries(pam_options PRIVATE howdy_pam_option_catalog)

add_library(pam_message_locale STATIC src/runtime/message_locale.cpp)
howdy_configure_pam_target(pam_message_locale)

add_library(
 pam_runtime STATIC
 src/runtime/auth_helper_process.cpp
 src/runtime/auth_helper_process/internal.hpp
 src/runtime/auth_helper_process/io.cpp
 src/runtime/auth_helper_process/spawn.cpp
 src/runtime/child_process.cpp
 src/runtime/child_process/internal.hpp
 src/runtime/compare_process.cpp
 src/runtime/compare_process/spawn.cpp
 src/runtime/environment.cpp
 src/runtime/lid_probe.cpp
 src/runtime/runtime_session.cpp
 src/runtime/session_probe.cpp
)
howdy_configure_pam_target(pam_runtime)
if(HOWDY_HAVE_PIDFD_SPAWN)
  # Public, so tests that check the pidfd_spawn path see the same choice.
  target_compile_definitions(pam_runtime PUBLIC HOWDY_HAVE_PIDFD_SPAWN=1)
endif()
target_link_libraries(
 pam_runtime
 PUBLIC PAM::PAM howdy_runtime_descriptor_message
 PRIVATE howdy_runtime_config_loader howdy_runtime_descriptors pam_explicit_config_path
)

add_library(
 pam_conversation_response STATIC
 src/prompt/conversation_response.cpp
)
howdy_configure_pam_target(pam_conversation_response)
target_link_libraries(pam_conversation_response PUBLIC PAM::PAM)

add_library(
 pam_prompt_core STATIC
 src/prompt/internal_fd.cpp
 src/prompt/prompt_coordinator.cpp
 src/prompt/workaround.cpp
)
howdy_configure_pam_target(pam_prompt_core)
target_link_libraries(pam_prompt_core PUBLIC PAM::PAM PRIVATE Threads::Threads)

add_library(
 pam_observed_prompt_conversation STATIC
 src/prompt/observed_prompt_conversation.cpp
 src/prompt/conversation_restore/internal.hpp
)
howdy_configure_pam_target(pam_observed_prompt_conversation)
target_link_libraries(
 pam_observed_prompt_conversation
 PUBLIC PAM::PAM
 PRIVATE pam_conversation_response
)

add_library(
 pam_prompt STATIC
 src/prompt/prompt_submitter.cpp
 src/prompt/pam_conversation.cpp
 src/prompt/native_prompt_conversation.cpp
 src/prompt/native_prompt_input.cpp
)
howdy_configure_pam_target(pam_prompt)
target_link_libraries(
 pam_prompt
 PUBLIC PAM::PAM
 PRIVATE Threads::Threads PkgConfig::LIBEVDEV pam_prompt_core
         pam_conversation_response pam_observed_prompt_conversation
)

add_library(
 pam_module STATIC
 src/module/auth_eligibility.cpp
 src/module/auth_flow.cpp
 src/module/confirmation_message.cpp
 src/module/status_mapping.cpp
)
howdy_configure_pam_target(pam_module)
target_compile_definitions(
 pam_module
 PRIVATE
  LOCALEDIR="${CMAKE_INSTALL_FULL_LOCALEDIR}"
)
target_link_libraries(
 pam_module
 PUBLIC PAM::PAM
 PRIVATE pam_options pam_prompt pam_runtime pam_explicit_config_path
)

add_library(pam_entrypoint STATIC src/module/entrypoint.cpp)
howdy_configure_pam_target(pam_entrypoint)
target_link_libraries(
 pam_entrypoint
 PUBLIC PAM::PAM
 PRIVATE pam_message_locale
)

add_library(
 pam_production_entrypoint STATIC
 src/module/production_entrypoint.cpp
)
howdy_configure_pam_target(pam_production_entrypoint)
target_link_libraries(
 pam_production_entrypoint
 PUBLIC pam_entrypoint
 PRIVATE pam_module pam_prompt pam_runtime
)

# OBJECT so the pam_sm_* symbols are always linked (nothing references them).
add_library(
 pam_unsupported_entrypoints OBJECT
 src/module/main/unsupported_entrypoints.cpp
)
howdy_configure_pam_target(pam_unsupported_entrypoints)
target_link_libraries(pam_unsupported_entrypoints PRIVATE PAM::PAM)

add_library(pam_howdy MODULE src/module/main.cpp)
howdy_configure_pam_target(pam_howdy)
target_link_libraries(
 pam_howdy
 PRIVATE pam_production_entrypoint pam_unsupported_entrypoints
         pam_explicit_config_path
)
target_link_options(pam_howdy PRIVATE "LINKER:--exclude-libs,ALL")
set_target_properties(pam_howdy PROPERTIES PREFIX "" OUTPUT_NAME "pam_howdy")
# PAM runs inside every authenticating process: keep vision, storage writers, the CLI, compare, and
# their libraries out of it. Known gap: howdy_runtime_config_loader still carries runtime_paths
# and the environment-override defaults (compiled out by pam_explicit_config_path) until they
# move to their own targets.
string(
 CONCAT pam_forbidden_why
 "INV-PAM-ISO-001: pam_howdy never links vision, OpenCV, the model store writers or codec, "
 "yyjson, the CLI, libcurl, OpenSSL, compare, or model assets"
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
 DOCS "pam/AGENTS.md"
 FORBIDDEN
  howdy_opencv PkgConfig::OPENCV5
  howdy_vision_core howdy_frame_processing howdy_preview_engine howdy_face_model
  howdy_test_preview
  howdy_user_models howdy_user_model_codec PkgConfig::YYJSON
  howdy_cli howdy_cli_core howdy_command_catalog PkgConfig::LIBCURL PkgConfig::OPENSSL
  howdy_model_file
 FORBIDDEN_REGEX "^howdy_compare_" "_testing$"
)
howdy_install(
 TARGETS pam_howdy
 LIBRARY DESTINATION "${HOWDY_PAM_DIR}"
)

if(BUILD_TESTING)
  cmake_push_check_state(RESET)
  set(CMAKE_REQUIRED_LIBRARIES PAM::PAM)
  check_cxx_source_compiles(
  [=[
   #include <security/pam_appl.h>
   int main() {
    pam_handle_t *handle = nullptr;
    pam_conv conversation{};
    return pam_start_confdir(
     "howdy-test", "nobody", &conversation, "/tmp", &handle);
   }
  ]=]
  HOWDY_HAVE_PAM_START_CONFDIR
 )
  cmake_pop_check_state()

  function(howdy_add_pam_test target test_name)
    add_executable(${target} ${ARGN})
    howdy_configure_pam_test_target(${target})
    if(HOWDY_HAVE_PAM_START_CONFDIR)
      # See PamStartForTest in pam/tests/include/pam_test_support.hpp.
      target_compile_definitions(
        ${target} PRIVATE HOWDY_PAM_TEST_CONFDIR="${PROJECT_SOURCE_DIR}/pam/tests/confdir")
    endif()
    add_test(NAME ${test_name} COMMAND ${target})
  endfunction()

  include(cmake/tests/module.cmake)
  include(cmake/tests/runtime.cmake)
  include(cmake/tests/prompt.cmake)
  include(cmake/tests/integration.cmake)
endif()
