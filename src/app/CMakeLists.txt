howdy_add_module(
  app KIND domain TIER 1
  SOURCES src/howdy.cpp src/howdy/cli.cpp src/howdy/completion.cpp src/howdy_entrypoint.cpp
          src/production_dependencies.cpp
  PUBLIC_DEPS howdy_command_catalog
  PRIVATE_DEPS howdy_config_schema howdy_runtime_paths howdy_version howdy_support howdy_base
)
