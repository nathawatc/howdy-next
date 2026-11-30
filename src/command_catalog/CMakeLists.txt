# The command contract app and cli share (INV-APP-001).
howdy_add_module(
  command_catalog
  KIND pure
  TIER 1
  SOURCES src/command_catalog.cpp src/command_catalog/validation.cpp
  PRIVATE_DEPS howdy_base
)
