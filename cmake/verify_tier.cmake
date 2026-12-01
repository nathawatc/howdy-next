# Review tier of a change (docs/INVARIANTS.md, Modules), shared by cmake/verify.cmake and
# tests/cmake/verify_test.cmake. Tier 2 paths are reviewed through their artifacts: goldens,
# fault and state evidence, and the privileged end-to-end summary.
#
# This path table stands in for the module graph until the module restructure generates one.

set(HOWDY_TIER2_PATH_REGEXES
  # OS-facing and security-boundary modules.
  "^src/(auth_helper|compare(_sandbox|_privileges)?|install_paths|model_assets|pam|protocol)/"
  "^src/(runtime_descriptors|support)/"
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
  "^(src/([^/]+/)?|bin/[^/]+/|tools/[^/]+/|docs/|completions/)?CMakeLists\\.txt$"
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
  "^src/(auth_helper|compare(_sandbox|_privileges)?|pam|runtime_descriptors)/"
  "^bin/"
  "^tests/e2e/"
  "^cmake/install_"
)

# Changes that need the Arch and Nix container builds (G11).
set(HOWDY_CONTAINER_PATH_REGEXES
  "^cmake/"
  "^(src/([^/]+/)?|bin/[^/]+/|tools/[^/]+/|docs/|completions/)?CMakeLists\\.txt$"
  "^CMakePresets\\.json$"
  "^flake\\.(nix|lock)$"
  "^nix/"
  "^ci/"
)

# Fuzz targets and the paths whose change makes G6 run them.
set(HOWDY_FUZZER_PATHS
  "howdy_runtime_descriptor_message_fuzzer=^src/protocol/|^cmake/howdy_module\\.cmake$"
  "howdy_config_key_file_fuzzer=^src/config/|^cmake/howdy_module\\.cmake$"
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

# Adds to <tier2_output> the paths that a module graph (build/<preset>/module_graph.json, written
# by howdy_finalize_modules) marks Tier 2: every path in a Tier 2 module, and the TIER2_PATHS of a
# Tier 1 module. Modules not yet converted are absent from the graph and keep the regex table.
function(howdy_graph_tier2_paths paths graph_file tier2_output)
  set(tier2 ${${tier2_output}})
  if(EXISTS "${graph_file}")
    file(READ "${graph_file}" graph)
    string(JSON module_count LENGTH "${graph}" modules)
    if(module_count GREATER 0)
      math(EXPR last_module "${module_count} - 1")
      foreach(index RANGE ${last_module})
        string(JSON name GET "${graph}" modules ${index} name)
        string(JSON tier GET "${graph}" modules ${index} tier)
        string(JSON override_count LENGTH "${graph}" modules ${index} tier2_paths)
        set(overrides)
        if(override_count GREATER 0)
          math(EXPR last_override "${override_count} - 1")
          foreach(override_index RANGE ${last_override})
            string(JSON override GET "${graph}" modules ${index} tier2_paths ${override_index})
            list(APPEND overrides "${override}")
          endforeach()
        endif()
        foreach(path IN LISTS paths)
          if(path MATCHES "^src/${name}/" AND (tier EQUAL 2 OR path IN_LIST overrides))
            list(APPEND tier2 "${path}")
          endif()
        endforeach()
      endforeach()
    endif()
  endif()
  list(REMOVE_DUPLICATES tier2)
  set(${tier2_output} "${tier2}" PARENT_SCOPE)
endfunction()
