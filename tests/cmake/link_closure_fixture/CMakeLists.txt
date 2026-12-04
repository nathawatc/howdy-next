cmake_minimum_required(VERSION 3.31)
project(howdy_link_closure_fixture NONE)

include("${HOWDY_SOURCE_DIR}/cmake/howdy_link_closure.cmake")

# Imported targets carry link interfaces without needing a compiler.
foreach(target IN ITEMS root middle leaf banned helper_testing)
  add_library(${target} STATIC IMPORTED)
endforeach()

if(CASE STREQUAL "clean")
  set_property(TARGET root PROPERTY INTERFACE_LINK_LIBRARIES middle)
  set_property(TARGET middle PROPERTY INTERFACE_LINK_LIBRARIES "$<LINK_ONLY:leaf>;-lplain")
  # A cycle must terminate.
  set_property(TARGET leaf PROPERTY INTERFACE_LINK_LIBRARIES "$<LINK_ONLY:middle>")
elseif(CASE STREQUAL "link-only")
  set_property(TARGET root PROPERTY INTERFACE_LINK_LIBRARIES middle)
  set_property(TARGET middle PROPERTY INTERFACE_LINK_LIBRARIES "$<LINK_ONLY:banned>")
elseif(CASE STREQUAL "regex")
  set_property(TARGET root PROPERTY INTERFACE_LINK_LIBRARIES helper_testing)
elseif(CASE STREQUAL "plain-item")
  set_property(TARGET root PROPERTY INTERFACE_LINK_LIBRARIES middle)
  set_property(TARGET middle PROPERTY INTERFACE_LINK_LIBRARIES "-lforbidden")
elseif(CASE STREQUAL "unprovable")
  set_property(TARGET root PROPERTY INTERFACE_LINK_LIBRARIES "$<$<BOOL:ON>:leaf>")
else()
  message(FATAL_ERROR "Unknown CASE '${CASE}'")
endif()

howdy_check_forbidden_closure(
  root
  RULE FIXTURE-FORBIDDEN
  INVARIANT "FIXTURE-INVARIANT: fixture invariant"
  FIX "fixture fix"
  DOCS "fixture docs"
  FORBIDDEN banned -lforbidden
  FORBIDDEN_REGEX "_testing$"
)
