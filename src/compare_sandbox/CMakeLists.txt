howdy_add_module(
  compare_sandbox KIND os_boundary TIER 2
  SOURCES src/sandbox.cpp
  PUBLIC_DEPS howdy_base
  PRIVATE_DEPS howdy_support
)
if(BUILD_TESTING)
  howdy_add_module_testing(compare_sandbox)
endif()
