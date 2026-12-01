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
target_link_libraries(howdy_config_template_test PRIVATE howdy_config_schema
                      howdy_config PkgConfig::INIREADER)

howdy_add_native_test(
 howdy_runtime_config_defaults_test
 native-runtime-config-defaults
 runtime_config_defaults_test.cpp
)
target_link_libraries(howdy_runtime_config_defaults_test PRIVATE
                      howdy_config_schema)
