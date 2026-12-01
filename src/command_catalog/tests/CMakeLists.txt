howdy_add_native_test(
 howdy_command_catalog_test
 native-command-catalog
 command_catalog_test.cpp
)
target_link_libraries(howdy_command_catalog_test PRIVATE howdy_command_catalog
  howdy_base howdy_support
)
