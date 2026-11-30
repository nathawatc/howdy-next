# The configured install locations (install_paths/install_paths.hpp, generated at configure time).
howdy_add_module(install_paths KIND interface TIER 2 TARGET howdy_install_paths)
target_include_directories(howdy_install_paths INTERFACE "${HOWDY_GENERATED_INSTALL_PATHS_DIR}")
