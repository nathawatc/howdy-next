add_executable(howdy_docs_generator main.cpp)
howdy_configure_native_target(howdy_docs_generator)
target_link_libraries(
 howdy_docs_generator
 PRIVATE
  howdy_command_catalog
  howdy_pam_option_catalog
  howdy_config_schema
  howdy_man_reference
)
