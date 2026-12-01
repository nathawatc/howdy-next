# Exercise security fixtures below an unrelated writable ancestor on every run,
# including builds outside /tmp. Each suite owns its fixture boundary below.
set(howdy_security_test_workdir
    "${CMAKE_CURRENT_BINARY_DIR}/world-writable-test-work")
file(MAKE_DIRECTORY "${howdy_security_test_workdir}")
file(
 CHMOD "${howdy_security_test_workdir}"
 PERMISSIONS
  OWNER_READ OWNER_WRITE OWNER_EXECUTE
  GROUP_READ GROUP_WRITE GROUP_EXECUTE
  WORLD_READ WORLD_WRITE WORLD_EXECUTE
)

howdy_add_native_test(
 howdy_file_security_test
 native-file-security
 file_security_test.cpp
)

howdy_add_native_test(
 howdy_atomic_files_test
 native-atomic-files
 atomic_files_test.cpp
)

howdy_set_tests_properties(
 native-auth-helper
 native-config-utils
 native-runtime-config-load
 native-runtime-config
 native-model-file
 native-user-models
 native-clear-cli
 native-config-cli
 native-disable-cli
 native-download-models
 native-snapshot-writer
 native-file-security
 native-atomic-files
 PROPERTIES WORKING_DIRECTORY "${howdy_security_test_workdir}"
)

howdy_set_tests_properties(
 native-runtime-config-load
 native-runtime-config
 PROPERTIES ENVIRONMENT "TMPDIR=${howdy_security_test_workdir}"
)

howdy_add_native_test(
 howdy_atomic_files_fallback_test
 native-atomic-files-fallback
 atomic_files_fallback_test.cpp
)
target_link_libraries(howdy_atomic_files_fallback_test PRIVATE howdy_support_testing)

howdy_add_native_test(
 howdy_fd_io_test
 native-fd-io
 fd_io_test.cpp
)
target_link_options(howdy_fd_io_test PRIVATE "LINKER:--wrap=read"
                      "LINKER:--wrap=__read_chk" "LINKER:--wrap=write")


howdy_add_native_test(
 howdy_passwd_lookup_test
 native-passwd-lookup
 passwd_lookup_test.cpp
)

howdy_add_native_test(
 howdy_invoking_user_env_test
 native-invoking-user-env
 invoking_user_env_test.cpp
)
target_link_libraries(howdy_invoking_user_env_test PRIVATE howdy_support_testing)

howdy_add_native_test(
 howdy_wayland_display_test
 native-wayland-display
 wayland_display_test.cpp
)

howdy_add_native_test(
 howdy_capture_device_path_test
 native-capture-device-path
 capture_device_path_test.cpp
)
target_link_libraries(howdy_capture_device_path_test PRIVATE howdy_support_testing)

howdy_add_native_test(
 howdy_capture_exposure_test
 native-capture-exposure
 capture_exposure_test.cpp
)
target_link_libraries(howdy_capture_exposure_test PRIVATE howdy_opencv)


howdy_add_native_test(
 howdy_cpu_topology_test
 native-cpu-topology
 cpu_topology_test.cpp
)

howdy_add_native_test(
 howdy_runtime_descriptor_message_test
 native-runtime-descriptor-message
 ${PROJECT_SOURCE_DIR}/src/protocol/tests/runtime_descriptor_message_test.cpp
)
target_link_libraries(
 howdy_runtime_descriptor_message_test
 PRIVATE howdy_runtime_descriptor_message
)

# The fuzz entry, run over fixed inputs so every build exercises it.
howdy_add_native_test(
 howdy_runtime_descriptor_message_fuzz_replay
 native-runtime-descriptor-message-fuzz-replay
 ${PROJECT_SOURCE_DIR}/src/protocol/tests/runtime_descriptor_message_fuzz.cpp
 ${PROJECT_SOURCE_DIR}/src/protocol/tests/runtime_descriptor_message_fuzz_replay.cpp
)
target_link_libraries(
 howdy_runtime_descriptor_message_fuzz_replay
 PRIVATE howdy_runtime_descriptor_message
)

if(HOWDY_BUILD_FUZZERS)
  howdy_add_native_fuzzer(
  howdy_runtime_descriptor_message_fuzzer
  ${PROJECT_SOURCE_DIR}/src/protocol/tests/runtime_descriptor_message_fuzz.cpp
  ${PROJECT_SOURCE_DIR}/src/protocol/src/runtime_descriptor_message.cpp
 )
endif()

add_executable(howdy_syscall_fault_matrix_test syscall_fault_matrix_test.cpp)
howdy_configure_native_test_target(howdy_syscall_fault_matrix_test)
target_link_libraries(howdy_syscall_fault_matrix_test PRIVATE howdy_support_testing)
add_test(NAME native-howdy-fault-matrix
         COMMAND howdy_syscall_fault_matrix_test "${CMAKE_CURRENT_SOURCE_DIR}/fault_matrix.tsv")

add_executable(howdy_commit_states_dump commit_states_dump.cpp)
howdy_configure_native_test_target(howdy_commit_states_dump)
howdy_add_golden_test(native-howdy-state-diagrams GOLDEN golden/commit_states.mmd
                     COMMAND "$<TARGET_FILE:howdy_commit_states_dump>")

howdy_add_native_test(howdy_secure_open_test native-support-secure-open secure_open_test.cpp)
target_link_libraries(howdy_secure_open_test PRIVATE howdy_support_testing)

howdy_add_native_test(howdy_support_identity_test native-support-identity identity_test.cpp)
target_link_libraries(howdy_support_identity_test PRIVATE howdy_support_testing)
