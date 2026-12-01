cmake_minimum_required(VERSION 3.31)

# The single verification entrypoint. Run from the repository root:
#   cmake -P cmake/verify.cmake                      # SCOPE=auto: gates for the change's tier
#   cmake -DSCOPE=all -P cmake/verify.cmake          # every gate except G10 and G11
#   cmake -DSCOPE=module:<m> -P cmake/verify.cmake   # G1, G4, G6 for <m>, G7, G8, G9, G12
#   cmake -DUPDATE_GOLDENS=ON -P cmake/verify.cmake  # rewrite goldens, then report their diff
#   cmake -DWITH_E2E=ON -DWITH_CONTAINERS=ON -P cmake/verify.cmake
# Other options: BASE (default main), GATES=G1,G7 (explicit list), FUZZ_SECONDS (default 60),
# PATHS (comma-separated changed paths instead of git), PRINT_TIER=ON (print the tier and exit),
# DRY_RUN=ON (print the plan without running it), VERIFY_DIR (logs and report, default
# build/verify), GRAPH (module graph for tiers, default build/debug/module_graph.json).
#
# Output: one "PASS|FAIL|SKIP <gate> <seconds>s" line per gate, the start of a failing gate's log,
# and a final "TIER=<n> RESULT=<PASS|FAIL|PLANNED> REPORT=build/verify/report.md" line. Logs are in
# build/verify/<gate>.log.

# cmake -P ignores -D options that follow the script, which would silently run the default scope.
set(after_script FALSE)
math(EXPR last_argument "${CMAKE_ARGC} - 1")
foreach(index RANGE 1 ${last_argument})
  if(after_script AND CMAKE_ARGV${index} MATCHES "^-D")
    message(FATAL_ERROR "Put '${CMAKE_ARGV${index}}' before -P: cmake -D<option>=<value> -P "
                        "cmake/verify.cmake")
  endif()
  if(CMAKE_ARGV${index} STREQUAL "-P")
    set(after_script TRUE)
  endif()
endforeach()

include("${CMAKE_CURRENT_LIST_DIR}/verify_tier.cmake")
get_filename_component(source_dir "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT DEFINED VERIFY_DIR OR VERIFY_DIR STREQUAL "")
  set(VERIFY_DIR "${source_dir}/build/verify")
endif()
set(verify_dir "${VERIFY_DIR}")
set(report "${verify_dir}/report.md")

foreach(option IN ITEMS SCOPE BASE GATES FUZZ_SECONDS)
  if(NOT DEFINED ${option})
    set(${option} "")
  endif()
endforeach()
if(SCOPE STREQUAL "")
  set(SCOPE auto)
endif()
if(BASE STREQUAL "")
  set(BASE main)
endif()
if(FUZZ_SECONDS STREQUAL "")
  set(FUZZ_SECONDS 60)
endif()
if(NOT SCOPE MATCHES "^(auto|all|module:[a-z_]+)$")
  message(FATAL_ERROR "SCOPE must be auto, all or module:<name>, not '${SCOPE}'")
endif()
if(NOT FUZZ_SECONDS MATCHES "^[0-9]+$")
  message(FATAL_ERROR "FUZZ_SECONDS must be a whole number of seconds")
endif()

# ---- Changed paths and tier --------------------------------------------------------------------
if(DEFINED PATHS)
  string(REPLACE "," ";" changed_paths "${PATHS}")
else()
  find_program(git_executable git REQUIRED)
  execute_process(
    COMMAND "${git_executable}" merge-base HEAD "${BASE}"
    WORKING_DIRECTORY "${source_dir}"
    RESULT_VARIABLE merge_base_result
    OUTPUT_VARIABLE merge_base
    ERROR_VARIABLE merge_base_error
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
  if(NOT merge_base_result EQUAL 0)
    message(FATAL_ERROR "git merge-base HEAD ${BASE} failed: ${merge_base_error}")
  endif()
  execute_process(
    COMMAND "${git_executable}" -c core.quotePath=false diff --name-only "${merge_base}"
    WORKING_DIRECTORY "${source_dir}" OUTPUT_VARIABLE diff_paths COMMAND_ERROR_IS_FATAL ANY
  )
  execute_process(
    COMMAND "${git_executable}" -c core.quotePath=false ls-files --others --exclude-standard
    WORKING_DIRECTORY "${source_dir}" OUTPUT_VARIABLE untracked_paths COMMAND_ERROR_IS_FATAL ANY
  )
  string(REPLACE ";" "\\;" all_paths "${diff_paths}${untracked_paths}")
  string(REGEX REPLACE "\n+$" "" all_paths "${all_paths}")
  string(REPLACE "\n" ";" changed_paths "${all_paths}")
  list(REMOVE_DUPLICATES changed_paths)
endif()
if(NOT DEFINED GRAPH OR GRAPH STREQUAL "")
  set(GRAPH "${source_dir}/build/debug/module_graph.json")
endif()
howdy_paths_matching("${changed_paths}" HOWDY_TIER2_PATH_REGEXES tier2_paths)
howdy_graph_tier2_paths("${changed_paths}" "${GRAPH}" tier2_paths)
set(tier 1)
if(tier2_paths)
  set(tier 2)
endif()
howdy_paths_matching("${changed_paths}" HOWDY_E2E_PATH_REGEXES e2e_paths)
howdy_paths_matching("${changed_paths}" HOWDY_CONTAINER_PATH_REGEXES container_paths)

if(PRINT_TIER)
  message(NOTICE "TIER=${tier}")
  foreach(path IN LISTS tier2_paths)
    message(NOTICE "TIER2_PATH=${path}")
  endforeach()
  if(e2e_paths)
    message(NOTICE "REQUIRES=G10")
  endif()
  if(container_paths)
    message(NOTICE "REQUIRES=G11")
  endif()
  return()
endif()

# ---- Plan --------------------------------------------------------------------------------------
set(fuzzers)
foreach(entry IN LISTS HOWDY_FUZZER_PATHS)
  string(REGEX REPLACE "=.*$" "" fuzzer "${entry}")
  string(REGEX REPLACE "^[^=]*=" "" fuzzer_regex "${entry}")
  if(SCOPE STREQUAL "all")
    list(APPEND fuzzers "${fuzzer}")
    continue()
  endif()
  set(fuzzer_scope_paths "${changed_paths}")
  if(SCOPE MATCHES "^module:(.+)$")
    set(fuzzer_scope_paths "src/${CMAKE_MATCH_1}/")
  endif()
  foreach(path IN LISTS fuzzer_scope_paths)
    if(path MATCHES "${fuzzer_regex}")
      list(APPEND fuzzers "${fuzzer}")
      break()
    endif()
  endforeach()
endforeach()

if(NOT GATES STREQUAL "")
  string(REPLACE "," ";" gates "${GATES}")
elseif(SCOPE MATCHES "^module:")
  set(gates G1 G4 G6 G7 G8 G9 G12)
else()
  set(gates G1 G2 G3 G4 G5 G6 G7 G8 G9 G12)
endif()
if(WITH_E2E AND NOT "G10" IN_LIST gates)
  list(APPEND gates G10)
endif()
if(WITH_CONTAINERS AND NOT "G11" IN_LIST gates)
  list(APPEND gates G11)
endif()
foreach(gate IN LISTS gates)
  if(NOT gate MATCHES "^G([1-9]|1[0-2])$")
    message(FATAL_ERROR "Unknown gate '${gate}'")
  endif()
endforeach()

cmake_host_system_information(RESULT jobs QUERY NUMBER_OF_LOGICAL_CORES)
set(golden_env)
if(UPDATE_GOLDENS)
  set(golden_env "${CMAKE_COMMAND}" -E env HOWDY_UPDATE_GOLDENS=1)
endif()

# Each gate is a list of commands; "&&" separates them.
set(G1_commands
  "${CMAKE_COMMAND}" --preset debug &&
  "${CMAKE_COMMAND}" --build --preset debug --parallel ${jobs} &&
  ctest --preset debug)
set(G2_commands
  "${CMAKE_COMMAND}" --preset release -DHOWDY_WARNINGS_AS_ERRORS=ON &&
  "${CMAKE_COMMAND}" --build --preset release --parallel ${jobs} &&
  ctest --preset release)
set(G3_commands
  "${CMAKE_COMMAND}" -S "${source_dir}" -B "${source_dir}/build/nounity" -DCMAKE_UNITY_BUILD=OFF
  -DHOWDY_WARNINGS_AS_ERRORS=ON &&
  "${CMAKE_COMMAND}" --build "${source_dir}/build/nounity" --parallel ${jobs})
set(tidy_full FALSE)
foreach(path IN LISTS changed_paths)
  if(path MATCHES "(^|/)\\.clang-tidy$|^tests/cmake/lint_config\\.lock$")
    set(tidy_full TRUE)
  endif()
endforeach()
set(G4_commands
  "${CMAKE_COMMAND}" --preset debug &&
  "${CMAKE_COMMAND}" --build --preset debug --target howdy_version_metadata &&
  "${CMAKE_COMMAND}" -DBUILD_DIR=build/debug "-DBASE=${BASE}"
  -P "${source_dir}/cmake/tidy_incremental.cmake")
if(tidy_full)
  # A lint configuration change can affect every translation unit.
  list(APPEND G4_commands &&
    run-clang-tidy -p build/debug -quiet "${source_dir}/(src|bin|tools|tests)/")
endif()
set(G5_commands
  "${CMAKE_COMMAND}" --preset asan &&
  "${CMAKE_COMMAND}" --build --preset asan --parallel ${jobs} &&
  ctest --preset asan)
set(G6_commands)
if(fuzzers)
  set(G6_commands
    "${CMAKE_COMMAND}" --preset fuzz &&
    "${CMAKE_COMMAND}" --build --preset fuzz --parallel ${jobs} --target ${fuzzers})
  foreach(fuzzer IN LISTS fuzzers)
    set(corpus "${source_dir}/build/fuzz/corpus/${fuzzer}")
    if(NOT DRY_RUN)
      file(MAKE_DIRECTORY "${corpus}")
    endif()
    list(APPEND G6_commands &&
      "${source_dir}/build/fuzz/fuzzers/${fuzzer}" "-max_total_time=${FUZZ_SECONDS}" "${corpus}")
  endforeach()
endif()
set(G7_commands ${golden_env} ctest --preset debug -L golden)
set(G8_commands ctest --preset debug -R "^native-howdy-(module-boundaries|link-closure)")
string(CONCAT fault_check_pattern "^native-howdy-(invariant-registry|fault-matrix|state-coverage)$"
                                  "|^native-(config|storage)-fault-matrix$")
set(G9_commands ctest --preset debug -R "${fault_check_pattern}")
set(G10_commands
  "${CMAKE_COMMAND}" --preset e2e &&
  "${CMAKE_COMMAND}" --build --preset e2e --parallel ${jobs} &&
  ctest --preset e2e)
set(arch_image ghcr.io/nathawatc/howdy-next/ci-archlinux:latest)
string(CONCAT arch_script "set -e\n" "cmake --preset release -DHOWDY_WARNINGS_AS_ERRORS=ON\n"
                         "cmake --build --preset release --parallel \"$(nproc)\"\n"
                         "ctest --preset release\n")
file(READ "${source_dir}/.github/workflows/nix.yml" nix_workflow)
string(REGEX MATCH "image: ([^\n]*ci-nix:[^\n]*)" nix_image_line "${nix_workflow}")
set(nix_image "${CMAKE_MATCH_1}")
string(CONCAT nix_script "set -e\n" "bash ci/nix/check-prebuilt.sh\n"
                        "nix flake check --offline --no-update-lock-file --no-build --all-systems\n"
                        "nix build --offline --no-update-lock-file --no-link --max-jobs auto -L "
                        ".#checks.x86_64-linux.package\n")
# The same container runs as the run-local-ci skill and .github/workflows/{archlinux,nix}.yml.
set(G11_commands
  podman run --rm -v "${source_dir}:/workspace:ro" --tmpfs /workspace/build:rw,exec,notmpcopyup
  --workdir /workspace "${arch_image}" bash -c "${arch_script}" &&
  podman run --rm --network=none -v "${source_dir}:/workspace:ro" --workdir /workspace
  "${nix_image}" bash -c "${nix_script}")
set(G12_commands ctest --preset debug -R "^native-howdy-ctest-inventory$")

# ---- Run ---------------------------------------------------------------------------------------
file(MAKE_DIRECTORY "${verify_dir}")
set(result PASS)
set(report_rows)
set(skipped_required)

# Prints the start of a failing log: HOWDY findings first, then CTest's failure list, else the
# last 40 lines.
function(print_failure log)
  file(READ "${log}" text)
  string(REPLACE ";" "," text "${text}")
  string(FIND "${text}" "HOWDY-" howdy_position)
  string(FIND "${text}" "The following tests FAILED" ctest_position)
  if(NOT howdy_position EQUAL -1)
    string(SUBSTRING "${text}" ${howdy_position} -1 text)
  elseif(NOT ctest_position EQUAL -1)
    string(SUBSTRING "${text}" ${ctest_position} -1 text)
  else()
    string(REGEX MATCHALL "[^\n]*\n" all_lines "${text}")
    list(LENGTH all_lines line_count)
    if(line_count GREATER 40)
      math(EXPR first "${line_count} - 40")
      list(SUBLIST all_lines ${first} 40 all_lines)
    endif()
    string(JOIN "" text ${all_lines})
  endif()
  string(REGEX MATCHALL "[^\n]*\n?" head_lines "${text}")
  list(SUBLIST head_lines 0 40 head_lines)
  string(JOIN "" head "${head_lines}")
  message(NOTICE "${head}  log: ${log}")
endfunction()

foreach(gate IN LISTS gates)
  set(commands "${${gate}_commands}")
  set(log "${verify_dir}/${gate}.log")
  if(gate STREQUAL "G6" AND NOT fuzzers)
    message(NOTICE "SKIP ${gate} 0s (no fuzz target covers the change)")
    list(APPEND report_rows "| ${gate} | SKIP | no fuzz target covers the change |")
    continue()
  endif()
  if(gate STREQUAL "G10")
    execute_process(COMMAND id -u OUTPUT_VARIABLE uid OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT uid STREQUAL "0" AND NOT DRY_RUN)
      message(NOTICE "FAIL ${gate} 0s (needs root: run0 --setenv=HOWDY_E2E_USER=\"$USER\" "
                     "cmake -DGATES=G10 -P cmake/verify.cmake, see the run-privileged-e2e skill)")
      list(APPEND report_rows "| ${gate} | FAIL | not run as root |")
      set(result FAIL)
      continue()
    endif()
  endif()
  if(DRY_RUN)
    string(REPLACE ";&&;" "\n    && " plan "${commands}")
    string(REPLACE ";" " " plan "${plan}")
    message(NOTICE "PLAN ${gate} ${plan}")
    continue()
  endif()

  string(TIMESTAMP started "%s")
  file(WRITE "${log}" "")
  set(status PASS)
  set(command)
  foreach(word IN LISTS commands ITEMS &&)
    if(NOT word STREQUAL "&&")
      list(APPEND command "${word}")
      continue()
    endif()
    file(APPEND "${log}" "\n$ ${command}\n")
    execute_process(
      COMMAND ${command}
      WORKING_DIRECTORY "${source_dir}"
      RESULT_VARIABLE command_result
      OUTPUT_VARIABLE command_output
      ERROR_VARIABLE command_output
    )
    file(APPEND "${log}" "${command_output}")
    set(command)
    if(NOT command_result EQUAL 0)
      set(status FAIL)
      break()
    endif()
  endforeach()
  string(TIMESTAMP finished "%s")
  math(EXPR seconds "${finished} - ${started}")
  message(NOTICE "${status} ${gate} ${seconds}s")
  list(APPEND report_rows "| ${gate} | ${status} | ${seconds}s, `build/verify/${gate}.log` |")
  if(status STREQUAL "FAIL")
    set(result FAIL)
    print_failure("${log}")
  endif()
  if(gate STREQUAL "G10")
    # The host-dependent e2e result is not a golden: its summary hash goes into the PR body.
    file(STRINGS "${log}" e2e_lines REGEX "Test +#[0-9]+: ")
    string(JOIN "\n" e2e_text ${e2e_lines})
    file(WRITE "${source_dir}/build/e2e/artifacts/e2e-summary.txt" "${status}\n${e2e_text}\n")
  endif()
endforeach()

if(e2e_paths AND NOT "G10" IN_LIST gates)
  list(APPEND skipped_required "G10 (privileged e2e: rerun with -DWITH_E2E=ON)")
endif()
if(container_paths AND NOT "G11" IN_LIST gates)
  list(APPEND skipped_required "G11 (Arch and Nix containers: rerun with -DWITH_CONTAINERS=ON)")
endif()
foreach(required IN LISTS skipped_required)
  message(NOTICE "REQUIRED ${required}")
endforeach()

# ---- Report ------------------------------------------------------------------------------------
if(DRY_RUN)
  set(result PLANNED)
endif()
set(text "# Verification report\n\n")
string(APPEND text "- Tier: ${tier}\n- Scope: ${SCOPE}\n- Base: ${BASE}\n- Result: ${result}\n")
list(LENGTH changed_paths changed_count)
string(APPEND text "- Changed paths: ${changed_count}\n\n## Gates\n\n| Gate | Result | Detail |\n")
string(APPEND text "| --- | --- | --- |\n")
foreach(row IN LISTS report_rows)
  string(APPEND text "${row}\n")
endforeach()
if(skipped_required)
  string(APPEND text "\n## Required before merge\n\n")
  foreach(required IN LISTS skipped_required)
    string(APPEND text "- ${required}\n")
  endforeach()
endif()
if(tier2_paths)
  string(APPEND text "\n## Tier 2 paths\n\n")
  foreach(path IN LISTS tier2_paths)
    string(APPEND text "- `${path}`\n")
  endforeach()
endif()
if(NOT DEFINED PATHS)
  execute_process(
    COMMAND "${git_executable}" diff --stat -- ":(glob)**/golden/**"
    WORKING_DIRECTORY "${source_dir}" OUTPUT_VARIABLE golden_stat
  )
  if(NOT golden_stat STREQUAL "")
    string(APPEND text "\n## Golden diffs\n\n```text\n${golden_stat}```\n")
  endif()
endif()
set(e2e_summary "${source_dir}/build/e2e/artifacts/e2e-summary.txt")
if("G10" IN_LIST gates AND EXISTS "${e2e_summary}")
  file(SHA256 "${e2e_summary}" e2e_hash)
  string(APPEND text "\ne2e-summary-sha256: ${e2e_hash}\n")
endif()
file(WRITE "${report}" "${text}")

set(report_shown "${report}")
cmake_path(IS_PREFIX source_dir "${report}" NORMALIZE report_in_tree)
if(report_in_tree)
  file(RELATIVE_PATH report_shown "${source_dir}" "${report}")
endif()
message(NOTICE "TIER=${tier} RESULT=${result} REPORT=${report_shown}")
if(result STREQUAL "FAIL")
  cmake_language(EXIT 1)
endif()
