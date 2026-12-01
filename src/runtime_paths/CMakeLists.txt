howdy_add_module(
  runtime_paths
  KIND domain
  TIER 2
  SOURCES src/runtime_paths.cpp
  PUBLIC_DEPS howdy_base
  PRIVATE_DEPS howdy_install_paths howdy_support
)
