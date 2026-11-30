howdy_add_pam_test(
 pam_options_test
 pam-options
 module/pam_options_test.cpp
)
target_link_libraries(pam_options_test PRIVATE pam_options)

howdy_add_pam_test(
 pam_entrypoint_test
 pam-entrypoint
 module/entrypoint_test.cpp
)
target_link_libraries(pam_entrypoint_test PRIVATE pam_entrypoint)

howdy_add_pam_test(
 pam_status_mapping_test
 pam-status-mapping
 module/status_mapping_test.cpp
)
target_link_libraries(pam_status_mapping_test PRIVATE pam_module)
target_compile_definitions(
 pam_status_mapping_test
 PRIVATE HOWDY_TEST_LOCALEDIR="${PROJECT_BINARY_DIR}/src/pam/po"
)
add_dependencies(pam_status_mapping_test howdy-gmo)
set_tests_properties(pam-status-mapping PROPERTIES SKIP_RETURN_CODE 77)

howdy_add_pam_test(
 pam_confirmation_message_test
 pam-confirmation-message
 module/confirmation_message_test.cpp
)
target_link_libraries(pam_confirmation_message_test PRIVATE pam_module)

howdy_add_pam_test(
 pam_auth_eligibility_test
 pam-auth-eligibility
 module/auth_eligibility_test.cpp
)
target_link_libraries(pam_auth_eligibility_test PRIVATE pam_module)

howdy_add_pam_test(
 pam_abi_entrypoints_test
 pam-abi-entrypoints
 module/abi_entrypoints_test.cpp
)
target_link_libraries(
 pam_abi_entrypoints_test
 PRIVATE pam_entrypoint pam_unsupported_entrypoints
)

howdy_add_pam_test(
 pam_auth_flow_helpers_test
 pam-auth-flow-helpers
 module/auth_flow_helpers_test.cpp
 module/auth_flow_integration_test.cpp
)
target_link_libraries(
 pam_auth_flow_helpers_test
 PRIVATE pam_entrypoint pam_module pam_production_entrypoint
         pam_explicit_config_path howdy_install_paths
)
# Lets auth-flow tests simulate module-context PAM_AUTHTOK items via pam_get_item.
target_link_options(
 pam_auth_flow_helpers_test
 PRIVATE "LINKER:--wrap=pam_get_item"
)


howdy_add_pam_test(
 pam_message_locale_test
 pam-message-locale
 runtime/message_locale_test.cpp
)
target_link_libraries(pam_message_locale_test PRIVATE pam_message_locale)

howdy_add_pam_test(
 pam_environment_test
 pam-environment
 runtime/environment_test.cpp
)
target_link_libraries(pam_environment_test PRIVATE pam_runtime)

howdy_add_pam_test(
 pam_session_probe_test
 pam-session-probe
 runtime/session_probe_test.cpp
)
target_link_libraries(pam_session_probe_test PRIVATE pam_runtime)

howdy_add_pam_test(
 pam_lid_probe_test
 pam-lid-probe
 runtime/lid_probe_test.cpp
)
target_link_libraries(pam_lid_probe_test PRIVATE pam_runtime)

howdy_add_pam_test(
 pam_child_spawn_test
 pam-child-spawn
 runtime/child_spawn_test.cpp
)
target_link_libraries(pam_child_spawn_test PRIVATE pam_runtime)
# Lets the test stand in for a kernel without clone3 or a pidfd_getpid that fails; harmless
# where glibc has no pidfd_spawn.
target_link_options(
 pam_child_spawn_test
 PRIVATE
 "LINKER:--wrap=pidfd_spawn"
 "LINKER:--wrap=pidfd_getpid"
)

howdy_add_pam_test(
 pam_runtime_session_test
 pam-runtime-session
 runtime/runtime_session_test.cpp
 runtime/runtime_session_spawn_test.cpp
 runtime/runtime_session_deadline_test.cpp
)
target_link_libraries(
 pam_runtime_session_test
 PRIVATE pam_runtime pam_explicit_config_path howdy_install_paths
)

howdy_add_pam_test(
 pam_process_wait_test
 pam-process-wait
 runtime/process_wait_test.cpp
)
target_link_libraries(pam_process_wait_test PRIVATE pam_runtime)

howdy_add_pam_test(
 pam_compare_process_runtime_test
 pam-compare-process-runtime
 runtime/compare_process_runtime_test.cpp
)
target_link_libraries(pam_compare_process_runtime_test PRIVATE pam_runtime howdy_install_paths)
target_link_options(
 pam_compare_process_runtime_test
 PRIVATE
  "LINKER:--wrap=pidfd_open"
  "LINKER:--wrap=ppoll"
  "LINKER:--wrap=__ppoll_chk"
  "LINKER:--wrap=kill"
  "LINKER:--wrap=waitpid"
  "LINKER:--wrap=pidfd_send_signal"
  "LINKER:--wrap=waitid"
)

howdy_add_pam_test(
 pam_prompt_workaround_test
 pam-prompt-workaround
 prompt/prompt_workaround_test.cpp
)
target_link_libraries(pam_prompt_workaround_test PRIVATE pam_prompt_core)

howdy_add_pam_test(
 pam_internal_fd_test
 pam-internal-fd
 prompt/internal_fd_test.cpp
)
target_link_libraries(pam_internal_fd_test PRIVATE pam_prompt)

howdy_add_pam_test(
 pam_native_prompt_conversation_test
 pam-native-prompt-conversation
 prompt/native_prompt_conversation_test.cpp
 prompt/native_prompt_terminal_test.cpp
 prompt/native_prompt_fd_test.cpp
 prompt/native_prompt_input_test.cpp
 prompt/native_prompt_pty_test.cpp
)
target_link_libraries(pam_native_prompt_conversation_test PRIVATE pam_prompt)

howdy_add_pam_test(
 pam_observed_prompt_conversation_test
 pam-observed-prompt-conversation
 prompt/observed_prompt_conversation_test.cpp
)
target_link_libraries(pam_observed_prompt_conversation_test PRIVATE pam_prompt)

howdy_add_pam_test(
 pam_conversation_response_test
 pam-conversation-response
 prompt/conversation_response_test.cpp
)
target_link_libraries(pam_conversation_response_test PRIVATE
                      pam_conversation_response)

howdy_add_pam_test(
 pam_conversation_test
 pam-conversation
 prompt/pam_conversation_test.cpp
)
target_link_libraries(pam_conversation_test PRIVATE pam_prompt)

howdy_add_pam_test(
 pam_prompt_coordinator_test
 pam-prompt-coordinator
 prompt/prompt_coordinator_test.cpp
 prompt/prompt_coordinator_modes_test.cpp
 prompt/prompt_coordinator_adapter_test.cpp
)
target_link_libraries(
 pam_prompt_coordinator_test
 PRIVATE pam_prompt_core pam_conversation_response
         pam_observed_prompt_conversation
)

howdy_add_pam_test(
 pam_prompt_coordinator_runtime_test
 pam-prompt-coordinator-runtime
 prompt/prompt_coordinator_runtime_test.cpp
)
target_link_libraries(
 pam_prompt_coordinator_runtime_test
 PRIVATE pam_prompt_core pam_runtime
)

target_link_options(
 pam_prompt_coordinator_runtime_test
 PRIVATE
  "LINKER:--wrap=eventfd"
  "LINKER:--wrap=eventfd_write"
)
