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
target_link_libraries(howdy_file_security_test PRIVATE howdy_base howdy_support)
add_test(NAME native-file-security-permissions COMMAND howdy_file_security_test --permissions)
set_tests_properties(native-file-security-permissions PROPERTIES SKIP_RETURN_CODE 77)

howdy_add_native_test(
 howdy_atomic_files_test
 native-atomic-files
 atomic_files_test.cpp
)
target_link_libraries(howdy_atomic_files_test PRIVATE howdy_base howdy_support)
add_test(NAME native-atomic-files-permissions COMMAND howdy_atomic_files_test --permissions)
set_tests_properties(native-atomic-files-permissions PROPERTIES SKIP_RETURN_CODE 77)

howdy_set_tests_properties(
 native-auth-helper
 native-config-utils
 native-config-utils-dutch
 native-config-utils-permissions
 native-config-utils-proc-locks
 native-runtime-config-load
 native-runtime-config
 native-model-file
 native-model-file-permissions
 native-user-models
 native-user-models-permissions
 native-clear-cli
 native-config-cli
 native-config-cli-editor-signals
 native-config-cli-permissions

 native-disable-cli
 native-download-models
 native-snapshot-writer
 native-file-security
 native-file-security-permissions
 native-atomic-files
 native-atomic-files-permissions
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
target_link_libraries(howdy_atomic_files_fallback_test PRIVATE howdy_support_testing
  howdy_support
)

howdy_add_native_test(
 howdy_fd_io_test
 native-fd-io
 fd_io_test.cpp
)
target_link_libraries(howdy_fd_io_test PRIVATE howdy_support)
target_link_options(howdy_fd_io_test PRIVATE "LINKER:--wrap=read"
                      "LINKER:--wrap=__read_chk" "LINKER:--wrap=write")


howdy_add_native_test(
 howdy_passwd_lookup_test
 native-passwd-lookup
 passwd_lookup_test.cpp
)
target_link_libraries(howdy_passwd_lookup_test PRIVATE howdy_support)

howdy_add_native_test(
 howdy_invoking_user_env_test
 native-invoking-user-env
 invoking_user_env_test.cpp
)
add_test(NAME native-invoking-user-env-unknown-uid
         COMMAND howdy_invoking_user_env_test --unknown-uid)
set_tests_properties(native-invoking-user-env-unknown-uid PROPERTIES SKIP_RETURN_CODE 77)
target_link_libraries(howdy_invoking_user_env_test PRIVATE howdy_support_testing
  howdy_support
)

howdy_add_native_test(
 howdy_wayland_display_test
 native-wayland-display
 wayland_display_test.cpp
)
target_link_libraries(howdy_wayland_display_test PRIVATE howdy_support)

howdy_add_native_test(
 howdy_capture_device_path_test
 native-capture-device-path
 capture_device_path_test.cpp
)
target_link_libraries(howdy_capture_device_path_test PRIVATE howdy_support_testing
  howdy_support
)

howdy_add_native_test(
 howdy_cpu_topology_test
 native-cpu-topology
 cpu_topology_test.cpp
)
target_link_libraries(howdy_cpu_topology_test PRIVATE howdy_support)

add_executable(howdy_syscall_fault_matrix_test syscall_fault_matrix_test.cpp)
howdy_configure_test_target(howdy_syscall_fault_matrix_test)
target_link_libraries(howdy_syscall_fault_matrix_test PRIVATE howdy_support_testing
  howdy_base howdy_support
)
add_test(NAME native-howdy-fault-matrix
         COMMAND howdy_syscall_fault_matrix_test)

howdy_add_native_test(howdy_secure_open_test native-support-secure-open secure_open_test.cpp)
target_link_libraries(howdy_secure_open_test PRIVATE howdy_support_testing
  howdy_base howdy_support
)

howdy_add_native_test(howdy_support_identity_test native-support-identity identity_test.cpp)
add_test(NAME native-support-identity-nonroot COMMAND howdy_support_identity_test --nonroot)
set_tests_properties(native-support-identity-nonroot PROPERTIES SKIP_RETURN_CODE 77)
target_link_libraries(howdy_support_identity_test PRIVATE howdy_support_testing
  howdy_base howdy_support
)

howdy_add_native_test(
 howdy_effective_identity_test
 native-effective-identity
 effective_identity_test.cpp
)
target_link_libraries(howdy_effective_identity_test PRIVATE howdy_support_testing
  howdy_support
)
target_link_options(
 howdy_effective_identity_test PRIVATE
  "LINKER:--wrap=geteuid"
  "LINKER:--wrap=getegid"
  "LINKER:--wrap=getgroups"
  "LINKER:--wrap=__getgroups_chk"
  "LINKER:--wrap=setgroups"
  "LINKER:--wrap=initgroups"
  "LINKER:--wrap=setegid"
  "LINKER:--wrap=seteuid"
)

howdy_add_native_test(
 howdy_permanent_privilege_drop_test
 native-permanent-privilege-drop
 permanent_privilege_drop_test.cpp
)
target_link_libraries(
 howdy_permanent_privilege_drop_test PRIVATE howdy_support_testing
                                             howdy_support
)
target_link_options(
 howdy_permanent_privilege_drop_test PRIVATE
  "LINKER:--wrap=getuid"
  "LINKER:--wrap=getgid"
  "LINKER:--wrap=getresuid"
  "LINKER:--wrap=getresgid"
  "LINKER:--wrap=setresgid"
  "LINKER:--wrap=setresuid"
  "LINKER:--wrap=initgroups"
  "LINKER:--wrap=prctl"
  "LINKER:--wrap=syscall"
)

foreach(target IN ITEMS howdy_passwd_lookup_test howdy_cpu_topology_test
                        howdy_syscall_fault_matrix_test)
  target_include_directories(${target} PRIVATE ../src)
endforeach()
