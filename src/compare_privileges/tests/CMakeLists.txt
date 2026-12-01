howdy_add_native_test(
 howdy_compare_privileges_test
 native-compare-privileges
 compare_privileges_test.cpp
 compare_privileges_non_root_test.cpp
 compare_privileges_privileged_test.cpp
 compare_privileges_fatal_test.cpp
)
target_link_libraries(
  howdy_compare_privileges_test PRIVATE
    howdy_compare_privileges howdy_base howdy_compare_sandbox
)

howdy_add_native_test(
 howdy_compare_seccomp_test
 native-compare-seccomp
 compare_sandbox_test.cpp
 compare_sandbox_seccomp_test.cpp
 compare_sandbox_seccomp_exec_test.cpp
)
target_link_libraries(
  howdy_compare_seccomp_test PRIVATE
    howdy_compare_privileges_testing howdy_compare_sandbox_testing howdy_support howdy_base
    howdy_compare_privileges howdy_compare_sandbox
)

add_executable(howdy_seccomp_allowlist_dump seccomp_allowlist_dump.cpp)
howdy_configure_test_target(howdy_seccomp_allowlist_dump)
target_link_libraries(howdy_seccomp_allowlist_dump PRIVATE howdy_compare_privileges)
set(howdy_seccomp_arch "${CMAKE_SYSTEM_PROCESSOR}")
if(howdy_seccomp_arch MATCHES "^(AMD64|amd64)$")
  set(howdy_seccomp_arch x86_64)
elseif(howdy_seccomp_arch STREQUAL "arm64")
  set(howdy_seccomp_arch aarch64)
endif()
set(howdy_seccomp_golden
    "${CMAKE_CURRENT_SOURCE_DIR}/golden/seccomp_allowlist-${howdy_seccomp_arch}.txt")
# Each architecture has its own syscall table and needs its own reviewed golden. To add one, create
# the empty file, reconfigure, and run the test with HOWDY_UPDATE_GOLDENS=1.
if(EXISTS "${howdy_seccomp_golden}")
  howdy_add_golden_test(
    native-compare-seccomp-allowlist
    GOLDEN "${howdy_seccomp_golden}"
    COMMAND ${howdy_test_emulator} "$<TARGET_FILE:howdy_seccomp_allowlist_dump>"
  )
else()
  message(STATUS "No seccomp allowlist golden for ${howdy_seccomp_arch}; "
                 "native-compare-seccomp-allowlist is not registered")
endif()

# Big-endian and other targets without a filter, on any build: rebuild only the filter.
# howdy_compare_privileges owns its sources for clang-tidy (INV-TIDY-001).
howdy_add_native_test(
 howdy_compare_sandbox_unsupported_arch_test
 native-compare-sandbox-unsupported-arch
 compare_sandbox_test.cpp
 compare_sandbox_seccomp_test.cpp
 compare_sandbox_seccomp_exec_test.cpp
 ../src/seccomp/seccomp.cpp
)
target_compile_definitions(
 howdy_compare_sandbox_unsupported_arch_test
 PRIVATE HOWDY_SECCOMP_UNSUPPORTED_ARCH=1
)
set_target_properties(
 howdy_compare_sandbox_unsupported_arch_test
 PROPERTIES HOWDY_SKIP_COMPILE_COMMANDS ON
)

foreach(test_target IN ITEMS howdy_compare_privileges_test howdy_compare_seccomp_test
                            howdy_seccomp_allowlist_dump
                            howdy_compare_sandbox_unsupported_arch_test)
  target_include_directories(${test_target} PRIVATE ../src)
endforeach()
target_link_libraries(
  howdy_compare_privileges_test PRIVATE howdy_compare_sandbox_testing howdy_support howdy_protocol
)
target_link_libraries(
  howdy_compare_sandbox_unsupported_arch_test PRIVATE
    howdy_compare_privileges_testing howdy_compare_sandbox_testing howdy_support howdy_base
    howdy_compare_privileges howdy_compare_sandbox
)
# Both probes apply real address-space limits and can load a live seccomp filter.
set_tests_properties(native-compare-seccomp native-compare-sandbox-unsupported-arch
                     PROPERTIES LABELS no-sanitizer)
