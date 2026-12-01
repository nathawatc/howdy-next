howdy_add_module(
  config_file
  KIND domain
  TIER 2
  PIC
  SOURCES src/secure_config_open.cpp src/secure_config_open/open_hooks.cpp
  PUBLIC_DEPS howdy_base howdy_support
)
if(BUILD_TESTING)
  howdy_add_module_testing(config_file SOURCES testing/src/open_hooks.cpp)
endif()
