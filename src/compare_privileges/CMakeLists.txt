howdy_add_module(
  compare_privileges KIND os_boundary TIER 2
  SOURCES src/privileges.cpp src/privileges/operations.cpp src/privileges/verification.cpp
          src/seccomp/seccomp.cpp
  PUBLIC_DEPS howdy_compare_sandbox
  PRIVATE_DEPS howdy_support howdy_protocol howdy_base
)
if(BUILD_TESTING)
  howdy_add_module_testing(compare_privileges)
endif()
