howdy_add_module(
  model_assets
  KIND domain
  TIER 2
  SOURCES src/model_file.cpp src/verified_model_asset.cpp
  PUBLIC_DEPS howdy_base howdy_support
  PRIVATE_DEPS PkgConfig::OPENSSL
)
