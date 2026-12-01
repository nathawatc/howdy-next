howdy_add_native_test(
 howdy_runtime_descriptor_message_test
 native-runtime-descriptor-message
 runtime_descriptor_message_test.cpp
)
target_link_libraries(
 howdy_runtime_descriptor_message_test
 PRIVATE howdy_protocol
)

# The fuzz entry, run over fixed inputs so every build exercises it.
howdy_add_native_test(
 howdy_runtime_descriptor_message_fuzz_replay
 native-runtime-descriptor-message-fuzz-replay
 runtime_descriptor_message_fuzz.cpp
 runtime_descriptor_message_fuzz_replay.cpp
)
target_link_libraries(
 howdy_runtime_descriptor_message_fuzz_replay
 PRIVATE howdy_protocol
)

if(HOWDY_BUILD_FUZZERS)
  howdy_add_native_fuzzer(
  howdy_runtime_descriptor_message_fuzzer
  runtime_descriptor_message_fuzz.cpp
  ${PROJECT_SOURCE_DIR}/src/protocol/src/runtime_descriptor_message.cpp
 )
endif()

howdy_add_native_test(howdy_helper_channel_test native-helper-channel helper_channel_test.cpp)
target_link_libraries(howdy_helper_channel_test PRIVATE howdy_protocol)
