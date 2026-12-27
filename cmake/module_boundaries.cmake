cmake_minimum_required(VERSION 3.31)

# Repository-wide module include, capability, and suppression checks
# (native-howdy-module-boundaries).
#   cmake -DSOURCE_DIR=<root> -DMODULE_GRAPH=<graph> -P cmake/module_boundaries.cmake
# Prints every finding in the HOWDY-<RULE> why/fix/docs format and exits 1 if there is any.

if(NOT DEFINED SOURCE_DIR OR SOURCE_DIR STREQUAL "")
  message(FATAL_ERROR "module_boundaries.cmake: SOURCE_DIR is required")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/repository_scan.cmake")
file(REAL_PATH "${SOURCE_DIR}" root)

set(findings 0)
set(registry_docs "docs/INVARIANTS.md")

set(prod_cpp_regex "^(src/[^/]+/(src|include)|bin|tools)/.*\\.(cpp|hpp|h|in)$")
set(test_cpp_regex "^(src/[^/]+/tests|tests)/.*\\.(cpp|hpp|h)$")

string(CONCAT nolint "NO" "LINT")
string(CONCAT pragma_regex "#[ \t]*pragma[ \t]+(GCC|clang)[ \t]+(diagnostic[ \t]+(ign" "ored|"
                           "warn" "ing)|optim" "ize)|_Pra" "gma[ \t]*\\(")

string(CONCAT fix_sup_prod "fix the finding (base/best_effort.hpp for tolerated exceptions, "
                           "named struct fields or base/strong_types.hpp for swappable "
                           "parameters)")

function(docs_for id output)
  set(${output} "${registry_docs} (${id})" PARENT_SCOPE)
endfunction()

include("${CMAKE_CURRENT_LIST_DIR}/module_include_rules.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/capability_rules.cmake")
howdy_load_module_graph()

howdy_scan_files("${root}" files)
foreach(path IN LISTS files)
  set(kind "")
  if(path MATCHES "${prod_cpp_regex}")
    set(kind prod)
  elseif(path MATCHES "${test_cpp_regex}")
    set(kind test)
  else()
    continue()
  endif()
  if(path MATCHES "^src/[^/]+/include/.*(internal\\.hpp|test_hooks|_testing|_test\\.hpp)")
    docs_for(INV-MOD-001 docs)
    howdy_scan_report(
      findings PUB-INTERNAL "${path}:1" "internal or test seam in a public include directory"
      "INV-MOD-001: a module's include/ holds only its public interface"
      "move it to src/<module>/src (private) or src/<module>/testing/include (test seam)"
      "${docs}")
  endif()
  howdy_scan_read("${root}/${path}" text)
  # Strip comments and string literals once for syntax-oriented checks; suppression scanning below
  # intentionally reads the raw `text` because NOLINT markers reside in comments.
  howdy_scan_strip_cpp_lexical("${text}" code_text)

  if(kind STREQUAL "test" AND NOT path STREQUAL "tests/include/test_outcome.hpp")
    # Reserve the diagnostic prefix and literal exit code for the shared outcome boundary.
    howdy_scan_lines("${text}" "\"(SKIP:|[^\"\n]* skipped:)" diagnostics)
    howdy_scan_lines("${code_text}"
      "[^a-zA-Z0-9_](return[ \t]+|_?[Ee]xit[ \t]*\\([ \t]*)77[^0-9]" exits)
    foreach(hit IN LISTS diagnostics exits)
      string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
      docs_for(INV-TEST-002 docs)
      howdy_scan_report(findings TEST-OUTCOME "${path}:${line_number}" "ad hoc test skip"
        "INV-TEST-002: printing a skip or swallowing a child status can report a false pass"
        "return howdy::test::Skip(reason).exit_code from a named case; relay kSkip from children"
        "${docs}")
    endforeach()
  endif()

  if(kind STREQUAL "prod" AND path MATCHES "^src/([^/]+)/(src|include)/")
    howdy_check_module_includes("${path}" "${code_text}" "${CMAKE_MATCH_1}")
  endif()

  # External headers enter through their owner's include directory.
  howdy_scan_lines("${code_text}" "#[ \t]*include[ \t]*\"\\.\\./" relative_hits)
  foreach(hit IN LISTS relative_hits)
    string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
    docs_for(INV-MOD-001 docs)
    howdy_scan_report(
      findings INC-RELATIVE "${path}:${line_number}" "relative include out of its directory"
      "INV-MOD-001: modules reach each other only through include directories"
      "include the header through its module's include/ or the module's private src/"
      "${docs}")
  endforeach()

  # SUP-BARE, SUP-PURE
  if(text MATCHES "${nolint}")
    howdy_scan_lines("${text}" "${nolint}" hits)
    foreach(hit IN LISTS hits)
      string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
      string(REGEX REPLACE "^[0-9]+:" "" line "${hit}")
      string(REGEX MATCHALL "${nolint}[A-Z]*(\\([^)]*\\))?" markers "${line}")
      foreach(marker IN LISTS markers)
        if(NOT marker MATCHES "\\(" OR marker MATCHES "\\*")
          docs_for(INV-LINT-001 docs)
          howdy_scan_report(
            findings SUP-BARE "${path}:${line_number}" "'${marker}' does not name its checks"
            "INV-LINT-001: every suppression names the checks it silences"
            "list the check, as ${nolint}(<check-name>), never a bare marker or a '*' glob"
            "${docs}")
        endif()
      endforeach()
      if(kind STREQUAL "prod")
        set(suppression_boundary FALSE)
        if(path MATCHES "^bin/pam_howdy/")
          set(suppression_boundary TRUE)
        elseif(path MATCHES "^src/([^/]+)/(src|include)/")
          set(module "${CMAKE_MATCH_1}")
          if(module_kind_${module} STREQUAL "os_boundary")
            set(suppression_boundary TRUE)
          endif()
        endif()
        docs_for(INV-LINT-002 docs)
        if(NOT suppression_boundary)
          howdy_scan_report(
            findings SUP-PURE "${path}:${line_number}" "production clang-tidy suppression"
            "INV-LINT-002: suppressions are limited to OS and PAM ABI boundaries"
            "${fix_sup_prod}" "${docs}")
        endif()
      endif()
    endforeach()
  endif()

  if(kind STREQUAL "prod")
    howdy_scan_lines("${code_text}" "${pragma_regex}" hits)
    foreach(hit IN LISTS hits)
      string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
      docs_for(INV-LINT-003 docs)
      howdy_scan_report(
        findings PRAGMA "${path}:${line_number}" "diagnostic pragma in production code"
        "INV-LINT-003: production code never silences or retunes compiler diagnostics"
        "fix the warning, since a pragma cannot be allowlisted in production" "${docs}")
    endforeach()

    howdy_check_capability_rules("${path}" "${code_text}")
  endif()
endforeach()

if(findings GREATER 0)
  message(NOTICE "module_boundaries: ${findings} finding(s)")
  cmake_language(EXIT 1)
endif()
message(STATUS "module_boundaries: no findings")
