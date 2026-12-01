howdy_add_module(
  protocol
  KIND os_boundary
  TIER 2
  PIC
  SOURCES src/runtime_descriptor_message.cpp src/helper_channel.cpp src/compare_verdict.cpp
  PUBLIC_DEPS howdy_support
  PRIVATE_DEPS howdy_base
)
