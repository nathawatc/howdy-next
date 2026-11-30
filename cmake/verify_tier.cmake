# Review tier of a change (docs/INVARIANTS.md, Modules), shared by cmake/verify.cmake and
# tests/cmake/verify_test.cmake. Tier 2 paths are reviewed through their artifacts: goldens,
# fault and state evidence, and the privileged end-to-end summary.
#
# This path table stands in for the module graph until the module restructure generates one.

set(HOWDY_TIER2_PATH_REGEXES
  # OS-facing and security-boundary modules.
  "^src/(auth_helper|compare|install_paths|model_assets|pam|protocol|support)/"
  "^src/config/src/(config_utils/file_ops\\.cpp|runtime_config_loader|runtime_paths)"
  "^src/storage/src/user_model_store/(mutations\\.cpp|readiness|transaction\\.cpp)"
  "^bin/"
  "^tests/e2e/"
  # Test seams, suppression and lint configuration.
  "(^|/)testing/"
  "(^|/)lint_suppressions\\.txt$"
  "^tests/cmake/(lint_config\\.lock|test_suppression_budget\\.txt)$"
  "(^|/)\\.clang-tidy$"
  # Build, install, packaging, CI and the invariant registry.
  "^cmake/"
  "^(src/|bin/[^/]+/|tools/[^/]+/|docs/|completions/)?CMakeLists\\.txt$"
  "^CMakePresets\\.json$"
  "^flake\\.(nix|lock)$"
  "^nix/"
  "^ci/"
  "^\\.github/workflows/"
  "^docs/INVARIANTS\\.md$"
  # Committed review artifacts.
  "(^|/)golden/"
)

# Changes that need the privileged installed end-to-end suite (G10).
set(HOWDY_E2E_PATH_REGEXES
  "^src/(auth_helper|compare|pam)/"
  "^bin/"
  "^tests/e2e/"
  "^cmake/install_"
)

# Changes that need the Arch and Nix container builds (G11).
set(HOWDY_CONTAINER_PATH_REGEXES
  "^cmake/"
  "^(src/|bin/[^/]+/|tools/[^/]+/|docs/|completions/)?CMakeLists\\.txt$"
  "^CMakePresets\\.json$"
  "^flake\\.(nix|lock)$"
  "^nix/"
  "^ci/"
)

# Fuzz targets and the paths whose change makes G6 run them.
set(HOWDY_FUZZER_PATHS
  "howdy_runtime_descriptor_message_fuzzer=^src/protocol/"
  "howdy_config_key_file_fuzzer=^src/config/"
)

# Sets <output> to the paths in <paths> matching any regex in the list named <regexes>.
function(howdy_paths_matching paths regexes output)
  set(matched)
  foreach(path IN LISTS paths)
    foreach(regex IN LISTS ${regexes})
      if(path MATCHES "${regex}")
        list(APPEND matched "${path}")
        break()
      endif()
    endforeach()
  endforeach()
  set(${output} "${matched}" PARENT_SCOPE)
endfunction()

# Sets <output> to 2 when any path is Tier 2, else 1 (an empty change is Tier 1).
function(howdy_review_tier paths output)
  howdy_paths_matching("${paths}" HOWDY_TIER2_PATH_REGEXES tier2)
  if(tier2)
    set(${output} 2 PARENT_SCOPE)
  else()
    set(${output} 1 PARENT_SCOPE)
  endif()
endfunction()
