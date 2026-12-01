howdy_add_module(
  docs KIND pure TIER 1 TARGET howdy_docs_reference
  SOURCES src/man_reference.cpp
  PUBLIC_DEPS howdy_command_catalog howdy_config_schema howdy_pam_catalog
  PRIVATE_DEPS howdy_base
)
