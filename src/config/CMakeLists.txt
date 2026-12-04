howdy_add_module(
  config
  KIND domain
  PIC
  SOURCES src/config_reader.cpp src/config_utils.cpp src/config_utils/file_ops.cpp
          src/config_utils/key_file.cpp src/config_validation.cpp src/runtime_config_loader.cpp
  PUBLIC_DEPS howdy_base howdy_config_schema howdy_config_file howdy_support
  PRIVATE_DEPS PkgConfig::INIREADER
)
