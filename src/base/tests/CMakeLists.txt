howdy_add_native_test(
 howdy_capture_device_path_syntax_test
 native-capture-device-path-syntax
 capture_device_path_syntax_test.cpp
)
target_link_libraries(howdy_capture_device_path_syntax_test PRIVATE howdy_base howdy_support)

howdy_add_native_test(
 howdy_user_names_test
 native-user-names
 user_names_test.cpp
)
target_link_libraries(howdy_user_names_test PRIVATE howdy_base howdy_support)

howdy_add_native_test(
 howdy_best_effort_test
 native-best-effort
 best_effort_test.cpp
)
target_link_libraries(howdy_best_effort_test PRIVATE howdy_base howdy_support)

howdy_add_native_test(howdy_base_types_test native-base-types base_types_test.cpp)
target_link_libraries(howdy_base_types_test PRIVATE howdy_base howdy_support)
