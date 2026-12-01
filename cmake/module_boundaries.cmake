cmake_minimum_required(VERSION 3.31)

# Repository-wide escape-hatch and comment rules (native-howdy-module-boundaries).
#   cmake -DSOURCE_DIR=<root> -DMODULE_GRAPH=<graph> -P cmake/module_boundaries.cmake
# Prints every finding in the HOWDY-<RULE> why/fix/docs format and exits 1 if there is any.
#
# Configuration, all under <root>/tests/cmake/:
#   lint_suppressions.txt       <RULE>|<path>|<exact trimmed line>|<INV-/UPS- tag>, one entry per
#                               allowed repo-wide CMAKE-HATCH or DECL-HATCH
#   test_suppression_budget.txt <test directory> <count>, the SUP-TEST ratchet
#   lint_config.lock            <sha256>  <path> for every .clang-tidy (TIDY-LOCK)
#
# Banned words and flags are spelled in pieces below so this file does not match its own rules.

if(NOT DEFINED SOURCE_DIR OR SOURCE_DIR STREQUAL "")
  message(FATAL_ERROR "module_boundaries.cmake: SOURCE_DIR is required")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/repository_scan.cmake")
file(REAL_PATH "${SOURCE_DIR}" root)

set(findings 0)
set(registry_docs "docs/INVARIANTS.md")
set(config_dir "tests/cmake")
set(allowlist_path "${config_dir}/lint_suppressions.txt")
set(budget_path "${config_dir}/test_suppression_budget.txt")
set(lock_path "${config_dir}/lint_config.lock")

set(prod_cpp_regex "^(src/[^/]+/(src|include)|bin|tools)/.*\\.(cpp|hpp|h|in)$")
set(test_cpp_regex "^(src/[^/]+/tests|tests)/.*\\.(cpp|hpp|h)$")
set(cmake_regex "(^|/)CMakeLists\\.txt$|\\.cmake(\\.in)?$")

set(sep "${HOWDY_SCAN_SEMICOLON}")
string(CONCAT nolint "NO" "LINT")
string(CONCAT defer_regex "[^A-Za-z0-9_](TO" "DO|FIX" "ME|HA" "CK|XX" "X|KLU" "DGE)"
                          "[^A-Za-z0-9_]")
string(CONCAT pragma_regex "#[ \t]*pragma[ \t]+(GCC|clang)[ \t]+(diagnostic[ \t]+(ign" "ored|"
                           "warn" "ing)|optim" "ize)|_Pra" "gma[ \t]*\\(")
string(CONCAT hatch_regex "[ \t\"(${sep}]-w[ \t\")${sep}]|-W" "no-[A-Za-z0-9=-]+|-f" "permissive|"
                          "CXX_CLANG_" "TIDY|SKIP_" "LINTING|HOWDY_SKIP_" "COMPILE_COMMANDS|"
                          "set_source_" "files_properties")
string(CONCAT decl_regex "extern[ \t]+\"C\"|[^A-Za-z0-9_](asm|__asm__)[ \t]*(volatile[ \t]*)?\\(|"
                         "__attribute__[ \t]*\\(\\([ \t]*we" "ak|gnu::we" "ak|"
                         "#[ \t]*include_" "next")
# Matched against lower-cased comment text.
string(CONCAT justify_regex "(^|[^a-z])(work ?around|temporar(y|ily)|for now|quick fix|"
                            "hack(y|ish)?|band-?aid|until upstream|known limitation)([^a-z]|$)")
set(tag_regex "(INV-[A-Z0-9][A-Z0-9-]*|UPS-[0-9][0-9][0-9])")

# Message text for the longer findings.
string(CONCAT fix_sup_prod "fix the finding (base/best_effort.hpp for tolerated exceptions, "
                           "named struct fields or base/strong_types.hpp for swappable "
                           "parameters), and allowlist only an ABI or upstream constraint in "
                           "${allowlist_path} with its INV-/UPS- tag")
string(CONCAT why_decl "INV-DECL-001: production code does not declare C linkage, inline assembly, "
                       "weak symbols or include_next outside allowlisted ABI sites")
string(CONCAT fix_decl "use the C++ declaration from the library's header, and allowlist only an "
                       "ABI or upstream header constraint in ${allowlist_path} with its INV-/UPS- "
                       "tag")
string(CONCAT why_hatch "INV-BUILD-002: warnings, clang-tidy and compile_commands coverage are "
                        "never switched off per target, file or flag")
string(CONCAT fix_hatch "remove the flag or property. A deliberate project-wide policy is "
                        "allowlisted line by line in ${allowlist_path} with its INV-/UPS- tag")
string(CONCAT fix_justify "add an INV-/UPS- tag to the comment and a ${registry_docs} row naming "
                          "what enforces it, or remove the workaround")

function(docs_for id output)
  set(${output} "${registry_docs} (${id})" PARENT_SCOPE)
endfunction()

howdy_registry_ids("${root}" registry_ids)
include("${CMAKE_CURRENT_LIST_DIR}/module_include_rules.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/capability_rules.cmake")
howdy_load_module_graph()

# ---- Allowlist ---------------------------------------------------------------------------------
set(allow_entries)
set(allow_origins)
file(GLOB module_allowlists RELATIVE "${root}" "${root}/src/*/lint_suppressions.txt"
     "${root}/bin/*/lint_suppressions.txt")
foreach(list_path IN ITEMS "${allowlist_path}" ${module_allowlists})
  if(NOT EXISTS "${root}/${list_path}")
    continue()
  endif()
  howdy_scan_read("${root}/${list_path}" allow_text)
  howdy_scan_split_lines("${allow_text}" allow_lines)
  set(allow_line_number 0)
  foreach(entry IN LISTS allow_lines)
    math(EXPR allow_line_number "${allow_line_number} + 1")
    if(entry MATCHES "^[ \t]*(#|$)")
      continue()
    endif()
    if(NOT entry MATCHES "^([A-Z-]+)\\|([^|]+)\\|(.+)\\|([^|]+)$")
      docs_for(INV-LINT-002 docs)
      howdy_scan_report(
        findings ALLOWLIST-FORMAT "${list_path}:${allow_line_number}"
        "malformed entry '${entry}'" "INV-LINT-002: every allowed suppression is one exact line"
        "write <RULE>|<path>|<exact trimmed line>|<INV-/UPS- tag>" "${docs}")
      continue()
    endif()
    set(entry_tag "${CMAKE_MATCH_4}")
    list(APPEND allow_origins "${list_path}:${allow_line_number}")
    list(APPEND allow_entries "${CMAKE_MATCH_1}|${CMAKE_MATCH_2}|${CMAKE_MATCH_3}")
    if(NOT entry_tag MATCHES "^${tag_regex}$" OR NOT entry_tag IN_LIST registry_ids)
      docs_for(INV-LINT-002 docs)
      howdy_scan_report(
        findings ALLOWLIST-TAG "${list_path}:${allow_line_number}"
        "tag '${entry_tag}' is not a row in ${registry_docs}"
        "INV-LINT-002: every allowed suppression points at the constraint that forces it"
        "add the ${entry_tag} row to ${registry_docs} or use an existing INV-/UPS- tag" "${docs}")
    endif()
  endforeach()
endforeach()

# Consumes one allowlist entry for <rule>|<path>|<trimmed line>; sets <output> to TRUE on a hit.
function(consume_allowed rule path line output)
  string(STRIP "${line}" trimmed)
  list(FIND allow_entries "${rule}|${path}|${trimmed}" index)
  if(index EQUAL -1)
    set(${output} FALSE PARENT_SCOPE)
    return()
  endif()
  if(ARGC EQUAL 5)
    list(GET allow_origins ${index} origin)
    string(REGEX REPLACE ":[0-9]+$" "" origin_path "${origin}")
    if(NOT origin_path STREQUAL ARGV4)
      set(${output} FALSE PARENT_SCOPE)
      return()
    endif()
  endif()
  list(REMOVE_AT allow_entries ${index})
  list(REMOVE_AT allow_origins ${index})
  set(allow_origins "${allow_origins}" PARENT_SCOPE)
  set(allow_entries "${allow_entries}" PARENT_SCOPE)
  set(${output} TRUE PARENT_SCOPE)
endfunction()

# ---- Budget ------------------------------------------------------------------------------------
set(budget_modules)
if(EXISTS "${root}/${budget_path}")
  file(STRINGS "${root}/${budget_path}" budget_lines)
  foreach(entry IN LISTS budget_lines)
    if(entry MATCHES "^[ \t]*(#|$)")
      continue()
    endif()
    if(NOT entry MATCHES "^([^ ]+) ([0-9]+)$")
      docs_for(INV-LINT-004 docs)
      howdy_scan_report(
        findings SUP-TEST "${budget_path}:1" "malformed budget line '${entry}'"
        "INV-LINT-004: test suppressions only ratchet down" "write <test directory> <count>"
        "${docs}")
      continue()
    endif()
    string(MAKE_C_IDENTIFIER "${CMAKE_MATCH_1}" budget_key)
    set(budget_${budget_key} ${CMAKE_MATCH_2})
    list(APPEND budget_modules "${CMAKE_MATCH_1}")
  endforeach()
endif()
set(test_modules)

# ---- Scan --------------------------------------------------------------------------------------
howdy_scan_files("${root}" files)
set(tidy_files)
foreach(path IN LISTS files)
  if(path MATCHES "(^|/)\\.clang-tidy$")
    list(APPEND tidy_files "${path}")
    continue()
  endif()
  set(kind "")
  if(path MATCHES "${prod_cpp_regex}")
    set(kind prod)
  elseif(path MATCHES "${test_cpp_regex}")
    set(kind test)
  elseif(path MATCHES "${cmake_regex}")
    set(kind cmake)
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

  if(kind STREQUAL "prod" AND path MATCHES "^src/([^/]+)/(src|include)/")
    howdy_check_module_includes("${path}" "${text}" "${CMAKE_MATCH_1}")
  endif()
  if(kind STREQUAL "prod" OR kind STREQUAL "test")
    # External headers enter through their owner's include directory.
    howdy_scan_lines("${text}" "#[ \t]*include[ \t]+\"\\.\\./" relative_hits)
    foreach(hit IN LISTS relative_hits)
      string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
      docs_for(INV-MOD-001 docs)
      howdy_scan_report(
        findings INC-RELATIVE "${path}:${line_number}" "relative include out of its directory"
        "INV-MOD-001: modules reach each other only through include directories"
        "include the header through its module's include/ or the module's private src/"
        "${docs}")
    endforeach()

    # SUP-BARE, SUP-PURE, SUP-OSB, SUP-NEVER, SUP-TEST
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
          set(local_allowlist "")
          if(path MATCHES "^bin/pam_howdy/")
            set(local_allowlist "bin/pam_howdy/lint_suppressions.txt")
          elseif(path MATCHES "^src/([^/]+)/(src|include)/")
            set(module "${CMAKE_MATCH_1}")
            if(module_kind_${module} STREQUAL "os_boundary")
              set(local_allowlist "src/${module}/lint_suppressions.txt")
            endif()
          endif()
          docs_for(INV-LINT-002 docs)
          if(local_allowlist STREQUAL "")
            howdy_scan_report(
              findings SUP-PURE "${path}:${line_number}" "production clang-tidy suppression"
              "INV-LINT-002: suppressions are limited to OS and PAM ABI boundaries"
              "${fix_sup_prod}" "${docs}")
            string(CONCAT forbidden_check "cppcoreguidelines-pro-type-(const-cast|"
                          "reinterpret-cast|cstyle-cast)|google-readability-casting|"
                          "bugprone-unsafe-functions|portability-restrict-system-includes|"
                          "misc-include-cleaner")
            if(markers MATCHES "[,(][ \t]*(${forbidden_check})[ \t]*[,)]")
              howdy_scan_report(
                findings SUP-NEVER "${path}:${line_number}"
                "production suppression of a boundary or cast check"
                "INV-LINT-002: boundary and cast checks always run in pure and domain modules"
                "fix the checked code or use an existing boundary API" "${docs}")
            endif()
          else()
            consume_allowed(SUP-OSB "${path}" "${line}" allowed "${local_allowlist}")
            if(NOT allowed)
              howdy_scan_report(
                findings SUP-OSB "${path}:${line_number}" "unlisted production suppression"
                "INV-LINT-002: each OS or PAM ABI suppression matches a reviewed constraint"
                "fix the code or record the exact line and invariant in ${local_allowlist}"
                "${docs}")
            endif()
          endif()
        endif()
      endforeach()
    endif()

    # PRAGMA (production) and its share of SUP-TEST (tests)
    howdy_scan_lines("${text}" "${pragma_regex}" hits)
    foreach(hit IN LISTS hits)
      string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
      if(kind STREQUAL "prod")
        docs_for(INV-LINT-003 docs)
        howdy_scan_report(
          findings PRAGMA "${path}:${line_number}" "diagnostic pragma in production code"
          "INV-LINT-003: production code never silences or retunes compiler diagnostics"
          "fix the warning, since a pragma cannot be allowlisted in production" "${docs}")
      endif()
    endforeach()

    if(kind STREQUAL "test")
      string(REGEX MATCHALL "${nolint}(NEXTLINE|BEGIN)?(\\(|[^A-Z(])" test_markers "${text}")
      string(REGEX MATCHALL "${pragma_regex}" test_pragmas "${text}")
      list(LENGTH test_markers marker_count)
      list(LENGTH test_pragmas pragma_count)
      math(EXPR suppression_count "${marker_count} + ${pragma_count}")
      if(suppression_count GREATER 0)
        # One budget per module's tests/ and per directory under the root tests/.
        if(path MATCHES "^(src/[^/]+/tests|tests/[^/]+)/")
          set(test_module "${CMAKE_MATCH_1}")
        else()
          string(REGEX REPLACE "/[^/]+$" "" test_module "${path}")
        endif()
        string(MAKE_C_IDENTIFIER "${test_module}" test_key)
        if(NOT DEFINED test_count_${test_key})
          set(test_count_${test_key} 0)
          list(APPEND test_modules "${test_module}")
        endif()
        math(EXPR test_count_${test_key} "${test_count_${test_key}} + ${suppression_count}")
      endif()
    endif()
  endif()

  if(kind STREQUAL "prod")
    howdy_check_capability_rules("${path}" "${text}")

    # DECL-HATCH
    howdy_scan_lines("${text}" "${decl_regex}" hits)
    foreach(hit IN LISTS hits)
      string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
      string(REGEX REPLACE "^[0-9]+:" "" line "${hit}")
      consume_allowed(DECL-HATCH "${path}" "${line}" allowed)
      if(NOT allowed)
        docs_for(INV-DECL-001 docs)
        howdy_scan_report(
          findings DECL-HATCH "${path}:${line_number}"
          "'${line}' bypasses the type system or linker" "${why_decl}" "${fix_decl}"
          "${docs}")
      endif()
    endforeach()
  endif()

  if(kind STREQUAL "cmake")
    # CMAKE-HATCH
    howdy_scan_lines("${text}" "${hatch_regex}" hits)
    foreach(hit IN LISTS hits)
      string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
      string(REGEX REPLACE "^[0-9]+:" "" line "${hit}")
      consume_allowed(CMAKE-HATCH "${path}" "${line}" allowed)
      if(NOT allowed)
        docs_for(INV-BUILD-002 docs)
        howdy_scan_report(
          findings CMAKE-HATCH "${path}:${line_number}" "'${line}' switches off a build check"
          "${why_hatch}" "${fix_hatch}"
          "${docs}")
      endif()
    endforeach()
  endif()

  if(kind STREQUAL "prod" OR kind STREQUAL "cmake")
    # CMT-DEFER
    howdy_scan_lines("${text}" "${defer_regex}" hits)
    foreach(hit IN LISTS hits)
      string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
      docs_for(INV-CMT-001 docs)
      howdy_scan_report(
        findings CMT-DEFER "${path}:${line_number}" "deferred-work marker"
        "INV-CMT-001: deferred-work markers do not land in production or build code"
        "fix it now, or open an issue and remove the marker" "${docs}")
    endforeach()

    # CMT-JUSTIFY: a comment block naming a workaround or limitation carries a registered tag
    # (INV-CMT-002).
    set(cmake_comment_regex "^([^\"#]|\"([^\"\\\\]|\\\\.)*\")*#(.*)$")
    set(cpp_comment_regex "^([^\"/]|\"([^\"\\\\]|\\\\.)*\"|/[^/*])*(//|/\\*)(.*)$")
    string(TOLOWER "${text}" lower_text)
    if(lower_text MATCHES "${justify_regex}")
      howdy_scan_split_lines("${text}" lines)
      set(block_text "")
      set(block_start 0)
      set(line_number 0)
      foreach(line IN LISTS lines ITEMS "<end>")
        math(EXPR line_number "${line_number} + 1")
        set(comment "")
        if(line STREQUAL "<end>")
          set(comment "")
        elseif(kind STREQUAL "cmake")
          if(line MATCHES "${cmake_comment_regex}")
            set(comment "${CMAKE_MATCH_3}")
          endif()
        elseif(line MATCHES "^[ \t]*\\*(.*)$")
          set(comment "${CMAKE_MATCH_1}")
        elseif(line MATCHES "${cpp_comment_regex}")
          set(comment "${CMAKE_MATCH_4}")
        endif()
        if(NOT comment STREQUAL "")
          if(block_text STREQUAL "")
            set(block_start ${line_number})
          endif()
          string(APPEND block_text " ${comment}")
          # A comment after code ends its own block.
          string(STRIP "${line}" stripped)
          if(stripped MATCHES "^(#|//|/\\*|\\*)")
            continue()
          endif()
        endif()
        if(NOT block_text STREQUAL "")
          string(TOLOWER "${block_text}" lower_block)
          if(lower_block MATCHES "${justify_regex}")
            string(REGEX MATCHALL "${tag_regex}" block_tags "${block_text}")
            set(registered FALSE)
            foreach(tag IN LISTS block_tags)
              if(tag IN_LIST registry_ids)
                set(registered TRUE)
              endif()
            endforeach()
            if(NOT registered)
              docs_for(INV-CMT-002 docs)
              howdy_scan_report(
                findings CMT-JUSTIFY "${path}:${block_start}"
                "workaround or limitation comment without a registered INV-/UPS- tag"
                "INV-CMT-002: workaround and limitation comments point at a registered invariant"
                "${fix_justify}"
                "${docs}")
            endif()
          endif()
          set(block_text "")
        endif()
      endforeach()
    endif()
  endif()
endforeach()

# ---- Stale allowlist entries -------------------------------------------------------------------
foreach(entry source IN ZIP_LISTS allow_entries allow_origins)
  docs_for(INV-LINT-002 docs)
  howdy_scan_report(
    findings ALLOWLIST-STALE "${source}" "'${entry}' matches no line"
    "INV-LINT-002: the allowlist names exactly the suppressions that exist"
    "remove the entry, or restore the exact line text it allowed" "${docs}")
endforeach()

# ---- SUP-TEST ratchet --------------------------------------------------------------------------
set(all_test_modules ${test_modules} ${budget_modules})
list(REMOVE_DUPLICATES all_test_modules)
list(SORT all_test_modules)
foreach(test_module IN LISTS all_test_modules)
  string(MAKE_C_IDENTIFIER "${test_module}" key)
  set(count 0)
  if(DEFINED test_count_${key})
    set(count ${test_count_${key}})
  endif()
  set(budget 0)
  if(DEFINED budget_${key})
    set(budget ${budget_${key}})
  endif()
  docs_for(INV-LINT-004 docs)
  if(count GREATER budget)
    howdy_scan_report(
      findings SUP-TEST "${test_module}:1"
      "${count} test suppressions, budget ${budget}"
      "INV-LINT-004: test suppressions only ratchet down"
      "fix the new finding instead of suppressing it. Raising the budget is a Tier 2 change"
      "${docs}")
  elseif(count LESS budget)
    howdy_scan_report(
      findings SUP-TEST "${budget_path}:1"
      "${test_module} has ${count} test suppressions, budget ${budget}"
      "INV-LINT-004: test suppressions only ratchet down"
      "lower '${test_module}' to ${count} in ${budget_path}" "${docs}")
  endif()
endforeach()

# ---- TIDY-LOCK ---------------------------------------------------------------------------------
set(locked_paths)
if(EXISTS "${root}/${lock_path}")
  file(STRINGS "${root}/${lock_path}" lock_lines)
  foreach(entry IN LISTS lock_lines)
    if(entry MATCHES "^[ \t]*(#|$)")
      continue()
    endif()
    if(NOT entry MATCHES "^([0-9a-f]+)  (.+)$")
      docs_for(INV-LINT-005 docs)
      howdy_scan_report(
        findings TIDY-LOCK "${lock_path}:1" "malformed lock line '${entry}'"
        "INV-LINT-005: clang-tidy configuration changes are deliberate and reviewed"
        "write <sha256>  <path>, as printed by cmake -E sha256sum <path>" "${docs}")
      continue()
    endif()
    set(locked_hash "${CMAKE_MATCH_1}")
    set(locked_path "${CMAKE_MATCH_2}")
    list(APPEND locked_paths "${locked_path}")
    docs_for(INV-LINT-005 docs)
    if(NOT EXISTS "${root}/${locked_path}")
      howdy_scan_report(
        findings TIDY-LOCK "${lock_path}:1" "${locked_path} is locked but no longer exists"
        "INV-LINT-005: clang-tidy configuration changes are deliberate and reviewed"
        "remove its line from ${lock_path} in the change that deleted it (Tier 2 review)"
        "${docs}")
      continue()
    endif()
    file(SHA256 "${root}/${locked_path}" actual_hash)
    if(NOT actual_hash STREQUAL locked_hash)
      howdy_scan_report(
        findings TIDY-LOCK "${locked_path}:1" "content differs from ${lock_path}"
        "INV-LINT-005: clang-tidy configuration changes are deliberate and reviewed"
        "if intended, record '${actual_hash}  ${locked_path}' in ${lock_path}, otherwise revert it"
        "${docs}")
    endif()
  endforeach()
endif()
foreach(tidy_file IN LISTS tidy_files)
  if(NOT tidy_file IN_LIST locked_paths)
    file(SHA256 "${root}/${tidy_file}" actual_hash)
    docs_for(INV-LINT-005 docs)
    howdy_scan_report(
      findings TIDY-LOCK "${tidy_file}:1" "clang-tidy configuration is not in ${lock_path}"
      "INV-LINT-005: clang-tidy configuration changes are deliberate and reviewed"
      "if intended, record '${actual_hash}  ${tidy_file}' in ${lock_path}, otherwise remove it"
      "${docs}")
  endif()
endforeach()

if(findings GREATER 0)
  message(NOTICE "module_boundaries: ${findings} finding(s)")
  cmake_language(EXIT 1)
endif()
message(STATUS "module_boundaries: no findings")
