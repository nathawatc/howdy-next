# The PAM option values the module parses and the manual documents (INV-DOCS-001).
howdy_add_module(
  pam_catalog
  KIND pure
  TIER 1
  SOURCES src/pam_option_catalog.cpp
  PRIVATE_DEPS howdy_base
)
