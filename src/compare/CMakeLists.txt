howdy_add_module(
  compare KIND domain TIER 2 TARGET howdy_compare_core
  SOURCES src/entrypoint.cpp src/entrypoint/descriptors.cpp src/entrypoint/reporting.cpp
          src/args.cpp src/capture_session.cpp src/engine.cpp src/logic.cpp src/processing.cpp
  PRIVATE_DEPS howdy_compare_privileges howdy_compare_sandbox howdy_config howdy_config_file
               howdy_config_schema
               howdy_model_assets howdy_protocol howdy_runtime_paths howdy_storage
               howdy_storage_readiness howdy_support howdy_vision howdy_base Threads::Threads
)
