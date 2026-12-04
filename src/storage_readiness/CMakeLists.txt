howdy_add_module(
  storage_readiness
  KIND domain
  PIC
  SOURCES src/user_model_descriptor.cpp
  PUBLIC_DEPS howdy_base howdy_support
)
