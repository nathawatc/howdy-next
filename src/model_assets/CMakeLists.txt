howdy_add_module(
  model_assets
  KIND domain
  TIER 2
  SOURCES src/model_file.cpp
  PUBLIC_DEPS howdy_support
  PRIVATE_DEPS howdy_base
)
