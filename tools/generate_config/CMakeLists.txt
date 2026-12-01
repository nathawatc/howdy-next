add_executable(howdy_config_generator main.cpp)
howdy_configure_native_target(howdy_config_generator)
target_link_libraries(howdy_config_generator PRIVATE howdy_config_template howdy_support)

add_custom_command(
 OUTPUT "${HOWDY_PACKAGED_CONFIG_PATH}"
 COMMAND
  "${CMAKE_COMMAND}"
  "-DHOWDY_PACKAGED_CONFIG_ACTION=prepare"
  "-DHOWDY_PACKAGED_CONFIG_CANDIDATE=${HOWDY_PACKAGED_CONFIG_CANDIDATE_PATH}"
  "-DHOWDY_PACKAGED_CONFIG_OUTPUT=${HOWDY_PACKAGED_CONFIG_PATH}"
  -P "${HOWDY_PACKAGED_CONFIG_SCRIPT}"
 COMMAND
  howdy_config_generator
  --output "${HOWDY_PACKAGED_CONFIG_CANDIDATE_PATH}"
 COMMAND
  "${CMAKE_COMMAND}"
  "-DHOWDY_PACKAGED_CONFIG_ACTION=publish"
  "-DHOWDY_PACKAGED_CONFIG_CANDIDATE=${HOWDY_PACKAGED_CONFIG_CANDIDATE_PATH}"
  "-DHOWDY_PACKAGED_CONFIG_OUTPUT=${HOWDY_PACKAGED_CONFIG_PATH}"
  -P "${HOWDY_PACKAGED_CONFIG_SCRIPT}"
 DEPENDS
  howdy_config_generator
  "${HOWDY_PACKAGED_CONFIG_SCRIPT}"
 COMMENT "Generating packaged Howdy config.ini"
 VERBATIM
)
add_custom_target(
 howdy_packaged_config ALL
 DEPENDS "${HOWDY_PACKAGED_CONFIG_PATH}"
)
