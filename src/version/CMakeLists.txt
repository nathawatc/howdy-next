# Build version metadata: howdy/version.hpp is regenerated on every build.
howdy_add_module(version KIND interface TIER 1 TARGET howdy_version)
target_include_directories(howdy_version INTERFACE "${HOWDY_GENERATED_VERSION_DIR}")
add_dependencies(howdy_version howdy_version_metadata)
