howdy_add_module(
  runtime_descriptors
  KIND domain
  TIER 2
  PIC
  SOURCES src/runtime_descriptors.cpp
  PUBLIC_DEPS howdy_protocol howdy_storage_readiness howdy_support
  PRIVATE_DEPS howdy_config_file howdy_base
)
