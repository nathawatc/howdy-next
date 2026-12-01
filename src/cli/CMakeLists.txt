howdy_add_module(
  cli KIND domain TIER 1
  SOURCES
    src/command_table.cpp
    src/add.cpp
    src/add/workflow.cpp
    src/clear.cpp
    src/config.cpp
    src/config/edit_session.cpp
    src/config/editor_process.cpp
    src/confirmation_prompt.cpp
    src/disable.cpp
    src/download_models.cpp
    src/list.cpp
    src/privilege_drop.cpp
    src/remove.cpp
    src/set.cpp
    src/snapshot.cpp
    src/snapshot/workflow.cpp
    src/test.cpp
    src/test/gui_probe.cpp
    src/test/preview_renderer.cpp
    src/test/preview_session.cpp
    src/test/workflow.cpp
  PUBLIC_DEPS howdy_command_catalog
  PRIVATE_DEPS howdy_base howdy_config howdy_config_defaults howdy_config_file
               howdy_config_schema howdy_storage howdy_storage_readiness howdy_vision
               howdy_model_assets howdy_runtime_paths howdy_support howdy_opencv
               PkgConfig::LIBCURL PkgConfig::OPENSSL
)
