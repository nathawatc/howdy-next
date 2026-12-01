howdy_add_module(
  storage_readiness
  KIND domain
  TIER 2
  PIC
  SOURCES src/user_model_descriptor.cpp
  PUBLIC_DEPS howdy_base howdy_support
)
