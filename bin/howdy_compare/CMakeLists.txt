install(SCRIPT "${PROJECT_BINARY_DIR}/cmake_install_prefix_guard.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/install_preflight-$<CONFIG>.cmake")

add_executable(howdy_compare main.cpp)
howdy_configure_native_target(howdy_compare)
target_link_libraries(howdy_compare PRIVATE howdy_compare_entrypoint)
set_target_properties(howdy_compare PROPERTIES OUTPUT_NAME "howdy-compare")
howdy_install(
 TARGETS howdy_compare
 RUNTIME DESTINATION "${HOWDY_HELPER_DIR}"
)

if(BUILD_TESTING)
  howdy_add_golden_test(
    native-howdy-compare-needed-libraries
    GOLDEN golden/needed.txt
    SCRIPT "${PROJECT_SOURCE_DIR}/cmake/golden/needed_libraries.cmake"
    DEFINES "READELF=${CMAKE_READELF}" "BINARY=$<TARGET_FILE:howdy_compare>"
  )
endif()
