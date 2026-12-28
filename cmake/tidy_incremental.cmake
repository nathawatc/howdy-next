cmake_minimum_required(VERSION 3.31)

# Runs clang-tidy on changes since BASE or the whole database with -DFULL=ON. Use
# build/debug: build/release enables _FORTIFY_SOURCE=3, which triggers known android-cloexec-open
# false positives on 3-argument open calls.

if(NOT DEFINED BUILD_DIR)
  message(FATAL_ERROR "BUILD_DIR is required")
endif()
if(NOT DEFINED BASE)
  set(BASE HEAD)
endif()

file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/.." project_root)
cmake_path(
 ABSOLUTE_PATH BUILD_DIR
 BASE_DIRECTORY "${project_root}"
 NORMALIZE
 OUTPUT_VARIABLE build_dir
)
set(compile_commands "${build_dir}/compile_commands.json")
if(NOT EXISTS "${compile_commands}")
  message(FATAL_ERROR "Missing ${compile_commands}")
endif()

function(run_tidy source_list)
  list(LENGTH ${source_list} count)
  if(count EQUAL 0)
    message(STATUS "No compile-database translation units are affected")
    return()
  endif()
  find_program(clang_tidy_executable NAMES clang-tidy REQUIRED)
  find_program(xargs_executable NAMES xargs REQUIRED)
  cmake_host_system_information(RESULT jobs QUERY NUMBER_OF_LOGICAL_CORES)
  if(jobs LESS 1)
    set(jobs 1)
  endif()
  message(STATUS "Running clang-tidy on ${count} translation unit(s)")
  execute_process(
    COMMAND printf "%s\\0" ${${source_list}}
    COMMAND "${xargs_executable}" -0 -n 1 -P "${jobs}"
            "${clang_tidy_executable}" -p "${build_dir}" -quiet
    WORKING_DIRECTORY "${project_root}"
    COMMAND_ERROR_IS_FATAL ANY
  )
endfunction()

function(run_full_tidy)
  file(READ "${compile_commands}" database)
  string(JSON count LENGTH "${database}")
  if(count EQUAL 0)
    message(FATAL_ERROR "Empty compilation database: ${compile_commands}")
  endif()
  set(sources)
  set(index 0)
  while(index LESS count)
    string(JSON source GET "${database}" ${index} file)
    if(NOT IS_ABSOLUTE "${source}")
      string(JSON directory GET "${database}" ${index} directory)
      cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${directory}")
    endif()
    cmake_path(NORMAL_PATH source)
    if(NOT source IN_LIST sources)
      string(REPLACE ";" "\\;" source "${source}")
      list(APPEND sources "${source}")
    endif()
    math(EXPR index "${index} + 1")
  endwhile()
  run_tidy(sources)
endfunction()

if(FULL)
  run_full_tidy()
  return()
endif()

find_program(git_executable NAMES git REQUIRED)

set(watched_paths .clang-tidy src bin tools tests)
execute_process(COMMAND "${git_executable}" -c core.quotePath=false diff
                --name-only "${BASE}" -- ${watched_paths} WORKING_DIRECTORY
                "${project_root}" OUTPUT_VARIABLE changed_output
                COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${git_executable}" -c core.quotePath=false ls-files
                --others --exclude-standard -- ${watched_paths} WORKING_DIRECTORY
                "${project_root}" OUTPUT_VARIABLE untracked_output
                COMMAND_ERROR_IS_FATAL ANY)
set(worktree_output "${changed_output}${untracked_output}")
string(REPLACE "\r\n" "\n" worktree_output "${worktree_output}")
string(REGEX REPLACE "\n+$" "" worktree_output "${worktree_output}")
if(worktree_output STREQUAL "")
  message(STATUS "No changed lint configuration or files under src/, bin/, tools/, or tests/")
  return()
endif()
string(REPLACE ";" "\\;" worktree_output "${worktree_output}")
string(REPLACE "\n" ";" changed_files "${worktree_output}")

set(changed_sources)
set(changed_headers)
foreach(path IN LISTS changed_files)
  if(path MATCHES "(^|/)\\.clang-tidy$" AND NOT path MATCHES "^tests/cmake/fixtures/")
    message(STATUS "Running clang-tidy on all translation units because the configuration changed")
    run_full_tidy()
    return()
  endif()
  # Invalid and intentionally uncompiled module-boundary fixtures are covered by their dedicated
  # repository-rule tests, not clang-tidy. Keep this exclusion narrow so ordinary sources cannot
  # silently disappear from the selected compilation database.
  if(path MATCHES "^tests/cmake/fixtures/")
    continue()
  endif()
  get_filename_component(extension "${path}" EXT)
  string(TOLOWER "${extension}" extension)
  if(extension MATCHES "^\\.(c|cc|cpp|cxx)$")
    cmake_path(
   ABSOLUTE_PATH path
   BASE_DIRECTORY "${project_root}"
   NORMALIZE
   OUTPUT_VARIABLE absolute_path
  )
    string(REPLACE ";" "\\;" absolute_path "${absolute_path}")
    list(APPEND changed_sources "${absolute_path}")
  elseif(extension MATCHES "^\\.(h|hh|hpp|hxx|inc)$")
    cmake_path(
   ABSOLUTE_PATH path
   BASE_DIRECTORY "${project_root}"
   NORMALIZE
   OUTPUT_VARIABLE absolute_path
  )
    string(REPLACE ";" "\\;" absolute_path "${absolute_path}")
    list(APPEND changed_headers "${absolute_path}")
  endif()
endforeach()
if(NOT changed_sources AND NOT changed_headers)
  message(STATUS "No changed C/C++ sources or headers")
  return()
endif()

find_program(clang_scan_deps_executable NAMES clang-scan-deps REQUIRED)
execute_process(
 COMMAND
  "${clang_scan_deps_executable}"
  "-compilation-database=${compile_commands}"
  -format=make
 WORKING_DIRECTORY "${project_root}"
 OUTPUT_VARIABLE dependency_output
 ERROR_VARIABLE dependency_error
 RESULT_VARIABLE dependency_result
)
if(NOT dependency_result EQUAL 0)
  message(FATAL_ERROR "clang-scan-deps failed:\n${dependency_error}")
endif()

string(REPLACE "\\\n" " " dependency_output "${dependency_output}")
string(REPLACE "\r\n" "\n" dependency_output "${dependency_output}")
string(REPLACE ";" "\\;" dependency_output "${dependency_output}")
string(REPLACE "\n" ";" dependency_rules "${dependency_output}")

set(database_sources)
set(affected_sources)
foreach(rule IN LISTS dependency_rules)
  if(NOT rule MATCHES ":")
    continue()
  endif()
  string(REGEX REPLACE "^[^:]*:[ ]*" "" raw_dependencies "${rule}")
  if(raw_dependencies STREQUAL "")
    continue()
  endif()
  separate_arguments(dependencies UNIX_COMMAND "${raw_dependencies}")
  list(GET dependencies 0 source)
  cmake_path(NORMAL_PATH source OUTPUT_VARIABLE source)
  if(NOT IS_ABSOLUTE "${source}")
    cmake_path(
   ABSOLUTE_PATH source
   BASE_DIRECTORY "${project_root}"
   NORMALIZE
   OUTPUT_VARIABLE source
  )
  endif()

  set(is_affected FALSE)
  list(FIND changed_sources "${source}" source_index)
  if(NOT source_index EQUAL -1)
    set(is_affected TRUE)
  endif()
  string(REPLACE ";" "\\;" database_source "${source}")
  list(FIND database_sources "${source}" database_source_index)
  if(database_source_index EQUAL -1)
    list(APPEND database_sources "${database_source}")
  endif()
  if(NOT is_affected)
    foreach(header IN LISTS changed_headers)
      list(FIND dependencies "${header}" header_index)
      if(NOT header_index EQUAL -1)
        set(is_affected TRUE)
        break()
      endif()
    endforeach()
  endif()
  if(is_affected)
    list(FIND affected_sources "${source}" affected_index)
    if(affected_index EQUAL -1)
      string(REPLACE ";" "\\;" source "${source}")
      list(APPEND affected_sources "${source}")
    endif()
  endif()
endforeach()
foreach(source IN LISTS changed_sources)
  list(FIND database_sources "${source}" database_source_index)
  if(database_source_index EQUAL -1)
    message(FATAL_ERROR
            "Changed source is absent from ${compile_commands}: ${source}\n"
            "Register its owning target for compile commands or mark it as an explicit fixture.")
  endif()
endforeach()

foreach(source IN LISTS affected_sources)
  file(RELATIVE_PATH relative_source "${project_root}" "${source}")
  message(STATUS "  ${relative_source}")
endforeach()

run_tidy(affected_sources)
