howdy_add_module(
  model_assets
  KIND domain
  SOURCES src/model_file.cpp src/validated_model_asset.cpp
  PUBLIC_DEPS howdy_base howdy_support
)
howdy_check_forbidden_closure(
  howdy_model_assets
  RULE LAYER
  INVARIANT "INV-MODEL-001: runtime model loading never links OpenSSL for SHA-256 verification"
  DOCS "docs/INVARIANTS.md (INV-MODEL-001)"
  FIX "keep full-file SHA-256 verification in download-models, not howdy_model_assets"
  FORBIDDEN PkgConfig::OPENSSL
)
