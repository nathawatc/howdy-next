howdy_add_module(
  auth_helper KIND domain TIER 2 TARGET howdy_auth_helper_core
  SOURCES src/command.cpp
  PRIVATE_DEPS howdy_runtime_descriptors howdy_runtime_paths howdy_protocol
               howdy_storage_readiness howdy_support howdy_base
)
