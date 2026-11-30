howdy_add_native_test(
 howdy_config_utils_test
 native-config-utils
 config_utils_test.cpp
 config_read_update_test.cpp
 config_atomic_replace_test.cpp
 config_path_security_test.cpp
)
target_link_libraries(howdy_config_utils_test PRIVATE howdy_config
                      PkgConfig::INIREADER Threads::Threads)

# The fuzz entry, run over fixed inputs so every build exercises it.
howdy_add_native_test(
 howdy_config_key_file_fuzz_replay
 native-config-key-file-fuzz-replay
 config_key_file_fuzz.cpp
 config_key_file_fuzz_replay.cpp
)
target_link_libraries(
 howdy_config_key_file_fuzz_replay
 PRIVATE howdy_config howdy_config_schema PkgConfig::INIREADER
)

if(HOWDY_BUILD_FUZZERS)
  howdy_add_native_fuzzer(
  howdy_config_key_file_fuzzer
  config_key_file_fuzz.cpp
  ${PROJECT_SOURCE_DIR}/src/config/src/config_reader.cpp
  ${PROJECT_SOURCE_DIR}/src/config/src/config_utils/key_file.cpp
 )
  target_link_libraries(
  howdy_config_key_file_fuzzer
  PRIVATE howdy_config_schema PkgConfig::INIREADER
 )
endif()

howdy_add_native_test(
 howdy_config_schema_test
 native-config-schema
 config_schema_test.cpp
)
target_link_libraries(howdy_config_schema_test PRIVATE howdy_config_schema)

howdy_add_native_test(
 howdy_config_template_test
 native-config-template
 config_template_test.cpp
)
target_link_libraries(howdy_config_template_test PRIVATE howdy_config_template
                      howdy_config PkgConfig::INIREADER)

add_executable(
 howdy_config_generator_test config_generator_test.cpp
)
howdy_configure_native_test_target(howdy_config_generator_test)
add_dependencies(howdy_config_generator_test howdy_config_generator)

add_test(
  NAME native-config-generator
  COMMAND howdy_config_generator_test "$<TARGET_FILE:howdy_config_generator>"
          ${howdy_test_emulator}
)

howdy_add_native_test(
 howdy_config_validation_test
 native-config-validation
 config_validation_test.cpp
)
target_compile_definitions(
 howdy_config_validation_test
 PRIVATE "HOWDY_PACKAGED_CONFIG_PATH=\"${HOWDY_PACKAGED_CONFIG_PATH}\""
)
add_dependencies(howdy_config_validation_test howdy_packaged_config)
target_link_libraries(
 howdy_config_validation_test
 PRIVATE howdy_config PkgConfig::INIREADER
)

howdy_add_native_test(
 howdy_runtime_paths_test
 native-runtime-paths
 runtime_paths_test.cpp
)
target_link_libraries(
 howdy_runtime_paths_test
 PRIVATE howdy_runtime_paths howdy_install_paths
)

howdy_add_native_test(
 howdy_runtime_config_load_test
 native-runtime-config-load
 runtime_config_load_test.cpp
)
target_link_libraries(
 howdy_runtime_config_load_test
 PRIVATE howdy_runtime_config_loader howdy_config_defaults howdy_runtime_paths
         howdy_config_file_testing
)

howdy_add_native_test(
 howdy_runtime_config_test
 native-runtime-config
 runtime_config_test.cpp
)
target_link_libraries(
 howdy_runtime_config_test
 PRIVATE howdy_runtime_config_loader
)

howdy_add_native_test(
 howdy_config_reader_test
 native-config-reader
 config_reader_test.cpp
)
target_link_libraries(
 howdy_config_reader_test
 PRIVATE howdy_config PkgConfig::INIREADER
)

howdy_add_native_test(
 howdy_runtime_config_defaults_test
 native-runtime-config-defaults
 runtime_config_defaults_test.cpp
)
target_link_libraries(howdy_runtime_config_defaults_test PRIVATE
                      howdy_runtime_config)
