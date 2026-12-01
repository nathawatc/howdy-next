howdy_add_module(
  config_defaults
  KIND domain
  TIER 1
  SOURCES src/default_runtime_config.cpp
  PUBLIC_DEPS howdy_config
  PRIVATE_DEPS howdy_runtime_paths howdy_support
)
