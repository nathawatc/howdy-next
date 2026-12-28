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
add_test(NAME native-compare-seccomp-live COMMAND howdy_compare_seccomp_test --live)
add_test(NAME native-compare-seccomp-emulated COMMAND howdy_compare_seccomp_test --emulated)
set_tests_properties(native-compare-seccomp-live native-compare-seccomp-emulated
                     PROPERTIES SKIP_RETURN_CODE 77)
# Keep the seccomp targets excluded: the probes install filters and apply real address-space limits.
set_tests_properties(native-compare-seccomp native-compare-sandbox-unsupported-arch
                     native-compare-seccomp-live native-compare-seccomp-emulated
                     PROPERTIES LABELS no-sanitizer)
