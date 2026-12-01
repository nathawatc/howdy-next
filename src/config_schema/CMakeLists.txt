howdy_add_module(
  config_schema
  KIND pure
  TIER 1
  PIC
  SOURCES src/config_schema.cpp src/config_schema/validation.cpp src/config_template.cpp
          src/runtime_config.cpp
  PUBLIC_DEPS howdy_base
)
