howdy_add_module(
  config
  KIND domain
  TIER 1
  PIC
  TIER2_PATHS src/config_utils/file_ops.cpp
  SOURCES src/config_reader.cpp src/config_utils.cpp src/config_utils/file_ops.cpp
          src/config_utils/key_file.cpp src/config_validation.cpp src/runtime_config_loader.cpp
  PUBLIC_DEPS howdy_config_schema howdy_config_file howdy_support
  PRIVATE_DEPS howdy_base PkgConfig::INIREADER
)
if(BUILD_TESTING)
  howdy_add_module_testing(config SOURCES testing/src/config_write_trace.cpp)
endif()
