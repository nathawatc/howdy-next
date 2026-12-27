set(pam_integration_dir "${CMAKE_CURRENT_SOURCE_DIR}")
add_executable(pam_installed_path_validator
               installed_pam_path_validator.cpp)
howdy_configure_test_target(pam_installed_path_validator)
add_executable(pam_installed_state_verifier
               installed_pam_state_verifier.cpp)
howdy_configure_test_target(pam_installed_state_verifier)
target_link_libraries(pam_installed_path_validator PRIVATE howdy_support)
target_link_libraries(
  pam_installed_state_verifier PRIVATE howdy_protocol howdy_model_assets howdy_base howdy_support
)
add_test(
 NAME pam-installed-setuid-path-validation
 COMMAND pam_installed_path_validator --self-test
)
add_test(NAME pam-installed-setuid-state-verifier
 COMMAND pam_installed_state_verifier --self-test)

add_executable(
  pam_installed_install_environment_test EXCLUDE_FROM_ALL
  installed_pam_install_environment_test.cpp
)
howdy_configure_test_target(pam_installed_install_environment_test)
target_link_libraries(pam_installed_install_environment_test PRIVATE howdy_support)

if(HOWDY_HAVE_PAM_START_CONFDIR)
  # Keep supported E2E sources in every compile database without making their executables part of
  # the default build. Privileged registration, installation, and execution remain below the
  # HOWDY_ENABLE_PRIVILEGED_TESTS guard.
  add_executable(pam_installed_e2e_driver EXCLUDE_FROM_ALL installed_pam_driver.cpp)
  howdy_configure_common_target(pam_installed_e2e_driver)
  target_link_libraries(pam_installed_e2e_driver PRIVATE PAM::PAM)
  add_executable(
    pam_installed_compare_e2e_probe EXCLUDE_FROM_ALL installed_compare_e2e_probe.cpp
  )
  howdy_configure_common_target(pam_installed_compare_e2e_probe)
  target_link_libraries(pam_installed_compare_e2e_probe PRIVATE howdy_protocol)
  add_executable(
    pam_installed_runtime_e2e_driver EXCLUDE_FROM_ALL installed_runtime_e2e_driver.cpp
  )
  howdy_configure_common_target(pam_installed_runtime_e2e_driver)

  target_link_libraries(
    pam_installed_runtime_e2e_driver
    PRIVATE howdy_pam_testing howdy_storage howdy_storage_readiness howdy_protocol
            howdy_model_assets howdy_base howdy_support howdy_config
  )
endif()

if(HOWDY_ENABLE_PRIVILEGED_TESTS)
  # Real credential changes and chown require the explicitly authorized root run.
  add_test(NAME native-support-identity-root COMMAND howdy_support_identity_test --root)
  add_test(NAME native-config-cli-owner-change COMMAND howdy_config_cli_test --owner-change)
  set_tests_properties(native-support-identity-root native-config-cli-owner-change
    PROPERTIES LABELS "privileged;no-sanitizer" SKIP_RETURN_CODE 77)
  set(
    pam_e2e_artifact_targets
    howdy_support_identity_test
    howdy_config_cli_test
    howdy
    howdy_compare
    howdy_auth_helper
    pam_howdy
    howdy_packaged_config
    howdy_docs
    howdy-gmo
    pam_installed_path_validator
    pam_installed_state_verifier
    pam_installed_install_environment_test
  )
  # Each argument stays quoted so an empty directory keeps its position.
  function(pam_add_installed_e2e_test test_name runner)
    add_test(
      NAME ${test_name}
      COMMAND
        "${runner}"
        "${pam_integration_dir}/installed_pam_setuid_e2e.sh"
        "$<TARGET_FILE:pam_installed_path_validator>"
        "$<TARGET_FILE:pam_installed_state_verifier>"
        "${PROJECT_BINARY_DIR}"
        "${CMAKE_INSTALL_PREFIX}"
        "${HOWDY_PAM_DIR}"
        "${HOWDY_HELPER_DIR}"
        "${HOWDY_CONFIG_DIR}"
        "${HOWDY_USER_MODELS_DIR}"
        ${ARGN}
    )
  endfunction()
  pam_add_installed_e2e_test(
    installed-pam-setuid-install-environment pam_installed_install_environment_test --install-only
  )
  if(HOWDY_HAVE_PAM_START_CONFDIR)
    list(
      APPEND pam_e2e_artifact_targets
      pam_installed_e2e_driver
      pam_installed_compare_e2e_probe
      pam_installed_runtime_e2e_driver
    )
    pam_add_installed_e2e_test(
      installed-pam-setuid-e2e bash
      "$<TARGET_FILE:pam_installed_e2e_driver>"
      "$<TARGET_FILE:pam_installed_runtime_e2e_driver>"
      "$<TARGET_FILE:pam_installed_compare_e2e_probe>"
    )
  else()
    add_test(
      NAME installed-pam-setuid-e2e
      COMMAND bash -c "echo 'SKIP: pam_start_confdir unavailable' && exit 77"
    )
  endif()
  add_custom_target(
   howdy-installed-e2e-artifacts
   DEPENDS ${pam_e2e_artifact_targets}
  )
  set_tests_properties(
  installed-pam-setuid-e2e installed-pam-setuid-install-environment
  PROPERTIES
   RUN_SERIAL TRUE
   LABELS "privileged;e2e;pam;setuid;no-sanitizer"
   SKIP_RETURN_CODE 77
   TIMEOUT 180
 )
endif()
