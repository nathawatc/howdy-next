howdy_add_native_test(
 howdy_user_model_path_test
 native-user-model-path
 user_model_path_test.cpp
)

howdy_add_native_test(
 howdy_user_model_label_test
 native-user-model-label
 user_model_label_test.cpp
)

target_link_libraries(howdy_user_model_path_test PRIVATE howdy_storage_readiness
  howdy_support
)
target_link_libraries(howdy_user_model_label_test PRIVATE howdy_storage_readiness
  howdy_support
)
