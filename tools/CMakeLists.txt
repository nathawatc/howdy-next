add_subdirectory(generate_config)
add_subdirectory(generate_docs)
add_subdirectory(install_preflight)

# INV-TIDY-001: the Arch image compiles this helper outside the normal build.
add_executable(howdy_model_pins EXCLUDE_FROM_ALL ../ci/archlinux/model_pins.cpp)
howdy_configure_common_target(howdy_model_pins)
target_link_libraries(howdy_model_pins PRIVATE howdy_model_assets)
