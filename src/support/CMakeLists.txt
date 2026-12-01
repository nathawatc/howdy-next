# The operating-system boundary: descriptors, path security, atomic files, identity lookups. Every
# libc call it makes on a path or descriptor goes through src/syscalls.cpp, the one table
# howdy_support_testing can fault (INV-SUP-003). pam_howdy links it, so it is built PIC.
howdy_add_module(
  support
  KIND os_boundary
  TIER 2
  PIC
  SOURCES
    src/atomic_files.cpp
    src/atomic_files/commit.cpp
    src/capture_device_path.cpp
    src/child_process.cpp
    src/cpu_topology.cpp
    src/fd_io.cpp
    src/file_lock.cpp
    src/file_security.cpp
    src/file_security/tree_target.cpp
    src/invoking_user.cpp
    src/invoking_user_env.cpp
    src/passwd_lookup.cpp
    src/privilege_drop.cpp
    src/prctl_types.cpp
    src/scoped_fd.cpp
    src/secure_open.cpp
    src/staged_file.cpp
    src/syscalls.cpp
    src/wayland_display.cpp
  PUBLIC_DEPS howdy_base
)

if(BUILD_TESTING)
  howdy_add_module_testing(
    support SOURCES testing/src/commit_trace.cpp testing/src/syscall_faults.cpp
  )
endif()
