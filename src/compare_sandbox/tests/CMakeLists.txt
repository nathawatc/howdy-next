howdy_add_native_test(
  howdy_compare_sandbox_test native-compare-sandbox
  compare_sandbox_test.cpp compare_sandbox_limit_test.cpp compare_sandbox_tracing_test.cpp
)
target_include_directories(howdy_compare_sandbox_test PRIVATE ../src)
target_link_libraries(
  howdy_compare_sandbox_test PRIVATE
    howdy_compare_sandbox_testing howdy_support howdy_base howdy_compare_sandbox
)
add_test(NAME native-compare-sandbox-tracing COMMAND howdy_compare_sandbox_test --tracing)
set_tests_properties(native-compare-sandbox-tracing PROPERTIES SKIP_RETURN_CODE 77)
# The real RLIMIT_AS is below ASan's reserved address space.
set_tests_properties(native-compare-sandbox native-compare-sandbox-tracing
                     PROPERTIES LABELS no-sanitizer)
