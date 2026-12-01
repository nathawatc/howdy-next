install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")
add_subdirectory(po)

howdy_add_module(
  pam KIND os_boundary TIER 2 PIC
  SOURCES
    src/module/pam_options.cpp
    src/runtime/message_locale.cpp
    src/runtime/auth_helper_process.cpp
    src/runtime/auth_helper_process/io.cpp
    src/runtime/auth_helper_process/spawn.cpp
    src/runtime/child_process.cpp
    src/runtime/compare_process.cpp
    src/runtime/compare_process/spawn.cpp
    src/runtime/environment.cpp
    src/runtime/lid_probe.cpp
    src/runtime/runtime_session.cpp
    src/runtime/session_probe.cpp
    src/prompt/conversation_response.cpp
    src/prompt/internal_fd.cpp
    src/prompt/prompt_coordinator.cpp
    src/prompt/workaround.cpp
    src/prompt/observed_prompt_conversation.cpp
    src/prompt/prompt_submitter.cpp
    src/prompt/pam_conversation.cpp
    src/prompt/native_prompt_conversation.cpp
    src/prompt/native_prompt_input.cpp
    src/module/auth_eligibility.cpp
    src/module/auth_flow.cpp
    src/module/confirmation_message.cpp
    src/module/status_mapping.cpp
    src/module/entrypoint.cpp
    src/state_trace.cpp
    src/module/production_entrypoint.cpp
  PUBLIC_DEPS PAM::PAM
  PRIVATE_DEPS howdy_base howdy_config howdy_config_file howdy_config_schema howdy_install_paths
               howdy_pam_catalog
               howdy_protocol howdy_runtime_descriptors howdy_storage_readiness howdy_support
               PkgConfig::LIBEVDEV Threads::Threads
)
target_compile_definitions(
  howdy_pam PUBLIC HOWDY_RUNTIME_CONFIG_EXPLICIT_PATH_ONLY
  PRIVATE LOCALEDIR="${CMAKE_INSTALL_FULL_LOCALEDIR}"
)
if(HOWDY_HAVE_PIDFD_SPAWN)
  target_compile_definitions(howdy_pam PUBLIC HOWDY_HAVE_PIDFD_SPAWN=1)
endif()

if(BUILD_TESTING)
  howdy_add_module_testing(pam)
  target_include_directories(howdy_pam_testing INTERFACE "${PROJECT_SOURCE_DIR}/src/pam/src")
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
    howdy_configure_test_target(${target})
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src/pam/src")
    target_link_libraries(
      ${target} PRIVATE howdy_pam_testing howdy_config howdy_config_schema howdy_install_paths
                        howdy_pam_catalog howdy_protocol howdy_runtime_descriptors Threads::Threads
    )
    if(HOWDY_HAVE_PAM_START_CONFDIR)
      # See PamStartForTest in src/pam/tests/include/pam_test/pam_test_support.hpp.
      target_compile_definitions(
        ${target} PRIVATE HOWDY_PAM_TEST_CONFDIR="${PROJECT_SOURCE_DIR}/src/pam/tests/confdir")
    endif()
    add_test(NAME ${test_name} COMMAND ${target})
  endfunction()

  add_subdirectory(tests)
endif()
