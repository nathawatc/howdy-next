howdy_add_native_test(
 howdy_config_utils_test
 native-config-utils
 config_utils_test.cpp
 config_read_update_test.cpp
 config_atomic_replace_test.cpp
 config_path_security_test.cpp
)
target_link_libraries(howdy_config_utils_test PRIVATE howdy_config
                      PkgConfig::INIREADER Threads::Threads
  howdy_base howdy_config_file howdy_config_schema howdy_support
)

add_test(NAME native-config-utils-dutch COMMAND howdy_config_utils_test --dutch)
add_test(NAME native-config-utils-permissions COMMAND howdy_config_utils_test --permissions)
add_test(NAME native-config-utils-proc-locks COMMAND howdy_config_utils_test --proc-locks)
set_tests_properties(
  native-config-utils-dutch native-config-utils-permissions native-config-utils-proc-locks
  PROPERTIES SKIP_RETURN_CODE 77
)

# The fuzz entry, run over fixed inputs so every build exercises it.
howdy_add_native_test(
 howdy_config_key_file_fuzz_replay
 native-config-key-file-fuzz-replay
 config_key_file_fuzz.cpp
 config_key_file_fuzz_replay.cpp
)
target_link_libraries(
  howdy_config_key_file_fuzz_replay PRIVATE
    howdy_config howdy_config_schema PkgConfig::INIREADER howdy_support
)

if(HOWDY_BUILD_FUZZERS)
  howdy_add_module_fuzzer(
    config howdy_config_key_file_fuzzer
    SOURCES config_key_file_fuzz.cpp ../src/config_reader.cpp ../src/config_utils/key_file.cpp
    DEPS howdy_config_schema howdy_config_file
         PkgConfig::INIREADER
  )
endif()

add_executable(
 howdy_config_generator_test config_generator_test.cpp
)
target_link_libraries(howdy_config_generator_test PRIVATE howdy_support)
howdy_configure_test_target(howdy_config_generator_test)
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
  howdy_config_validation_test PRIVATE
    howdy_config PkgConfig::INIREADER howdy_base howdy_config_schema howdy_support
)

howdy_add_native_test(
 howdy_runtime_config_load_test
 native-runtime-config-load
 runtime_config_load_test.cpp
)
target_link_libraries(
  howdy_runtime_config_load_test PRIVATE
    howdy_config howdy_config_defaults howdy_runtime_paths howdy_config_file_testing
    howdy_config_file howdy_config_schema howdy_support
)

howdy_add_native_test(
 howdy_runtime_config_test
 native-runtime-config
 runtime_config_test.cpp
)
target_link_libraries(
  howdy_runtime_config_test PRIVATE
    howdy_config howdy_base howdy_config_schema howdy_support
)

howdy_add_native_test(
 howdy_config_reader_test
 native-config-reader
 config_reader_test.cpp
)
target_link_libraries(
  howdy_config_reader_test PRIVATE
    howdy_config PkgConfig::INIREADER howdy_base howdy_config_schema howdy_support
)

add_test(NAME native-config-reader-dutch COMMAND howdy_config_reader_test --dutch)
set_tests_properties(native-config-reader-dutch PROPERTIES SKIP_RETURN_CODE 77)

howdy_add_native_test(
 howdy_config_fault_matrix_test
 native-config-fault-matrix
 config_fault_matrix_test.cpp
)
target_link_libraries(
  howdy_config_fault_matrix_test PRIVATE
    howdy_support_testing howdy_base howdy_config howdy_config_schema howdy_support
)

howdy_add_native_test(
 howdy_config_template_test
 native-config-template
 config_template_test.cpp
)
target_link_libraries(
  howdy_config_template_test PRIVATE
    howdy_config_schema howdy_config howdy_support PkgConfig::INIREADER
)
foreach(target IN ITEMS howdy_config_utils_test howdy_config_key_file_fuzz_replay
                        howdy_config_validation_test howdy_config_reader_test
                        howdy_config_template_test)
  target_include_directories(${target} PRIVATE ../src)
endforeach()

foreach(target IN ITEMS howdy_config_fault_matrix_test)
  target_include_directories(${target} PRIVATE ../src)
endforeach()
