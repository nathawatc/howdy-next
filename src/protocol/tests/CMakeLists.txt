howdy_add_native_test(
 howdy_runtime_descriptor_message_test
 native-runtime-descriptor-message
 runtime_descriptor_message_test.cpp
)
target_link_libraries(
  howdy_runtime_descriptor_message_test PRIVATE
    howdy_protocol howdy_base howdy_support
)

add_test(NAME native-runtime-descriptor-message-leaks
         COMMAND howdy_runtime_descriptor_message_test --leaks)
set_tests_properties(native-runtime-descriptor-message-leaks PROPERTIES SKIP_RETURN_CODE 77)

# The fuzz entry, run over fixed inputs so every build exercises it.
howdy_add_native_test(
 howdy_runtime_descriptor_message_fuzz_replay
 native-runtime-descriptor-message-fuzz-replay
 runtime_descriptor_message_fuzz.cpp
 runtime_descriptor_message_fuzz_replay.cpp
)
target_link_libraries(
  howdy_runtime_descriptor_message_fuzz_replay PRIVATE
    howdy_protocol howdy_base howdy_support
)

if(HOWDY_BUILD_FUZZERS)
  howdy_add_module_fuzzer(
    protocol howdy_runtime_descriptor_message_fuzzer
    SOURCES runtime_descriptor_message_fuzz.cpp ../src/runtime_descriptor_message.cpp
    DEPS howdy_support
  )
endif()

howdy_add_native_test(howdy_helper_channel_test native-helper-channel helper_channel_test.cpp)
target_link_libraries(howdy_helper_channel_test PRIVATE howdy_protocol
  howdy_base howdy_support
)
