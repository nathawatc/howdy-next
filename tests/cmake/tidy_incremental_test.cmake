cmake_minimum_required(VERSION 3.31)

foreach(required_variable IN ITEMS
 HOWDY_SOURCE_DIR
 HOWDY_TEST_ROOT
 HOWDY_GIT_EXECUTABLE
)
  if(NOT DEFINED ${required_variable} OR "${${required_variable}}" STREQUAL "")
    message(FATAL_ERROR
          "Missing tidy-incremental test variable: ${required_variable}")
  endif()
endforeach()

file(REMOVE_RECURSE "${HOWDY_TEST_ROOT}")
set(fixture_root "${HOWDY_TEST_ROOT}/fixture")
set(fake_bin "${fixture_root}/fake-bin")
set(build_dir "${fixture_root}/build/debug")
file(MAKE_DIRECTORY
 "${fixture_root}/cmake"
 "${fixture_root}/src/m/include"
 "${fixture_root}/src/m/src"
 "${fixture_root}/bin/tool"
 "${fixture_root}/tests/include"
 "${fixture_root}/src/m/generated"
 "${fixture_root}/other"
 "${fake_bin}"
 "${build_dir}"
)
file(COPY "${HOWDY_SOURCE_DIR}/cmake/tidy_incremental.cmake"
     DESTINATION "${fixture_root}/cmake")
file(WRITE "${build_dir}/compile_commands.json" "[]\n")

function(run_git)
  execute_process(
  COMMAND "${HOWDY_GIT_EXECUTABLE}" ${ARGV}
  WORKING_DIRECTORY "${fixture_root}"
  RESULT_VARIABLE git_result
  OUTPUT_QUIET
  ERROR_VARIABLE git_error
 )
  if(NOT git_result EQUAL 0)
    message(FATAL_ERROR "Git fixture command failed: ${git_error}")
  endif()
endfunction()

file(WRITE "${fixture_root}/.gitignore" "src/m/generated/\n")
file(WRITE "${fixture_root}/src/m/src/tracked.cpp"
     "int tracked() { return 1; }\n")
file(WRITE "${fixture_root}/src/m/src/consumer.cpp"
     "int consumer() { return 1; }\n")
file(WRITE "${fixture_root}/src/m/src/shared_tracked_consumer.cpp"
     "int shared_tracked_consumer() { return 1; }\n")
file(WRITE "${fixture_root}/bin/tool/shared_untracked_consumer.cpp"
     "int shared_untracked_consumer() { return 1; }\n")
file(WRITE "${fixture_root}/tests/include/shared_tracked.hpp" "#pragma once\n")
file(WRITE "${fixture_root}/src/m/src/ignored_consumer.cpp"
     "int ignored_consumer() { return 1; }\n")
run_git(init --quiet)
run_git(config user.email howdy-tidy-test@example.invalid)
run_git(config user.name Howdy-Tidy-Test)
run_git(
 add .gitignore src/m/src/tracked.cpp src/m/src/consumer.cpp
 src/m/src/shared_tracked_consumer.cpp bin/tool/shared_untracked_consumer.cpp
 tests/include/shared_tracked.hpp src/m/src/ignored_consumer.cpp
)
run_git(-c commit.gpgsign=false commit --quiet -m baseline)

file(WRITE "${fixture_root}/src/m/src/tracked.cpp"
     "int tracked() { return 2; }\n")
file(WRITE "${fixture_root}/tests/include/shared_tracked.hpp"
     "#pragma once\n// updated\n")
file(WRITE "${fixture_root}/tests/include/shared new.hpp" "#pragma once\n")
file(WRITE "${fixture_root}/bin/tool/new file.cpp" "int added() { return 1; }\n")
file(WRITE "${fixture_root}/src/m/include/new header.hpp" "#pragma once\n")
file(WRITE "${fixture_root}/src/m/generated/ignored.hpp" "#pragma once\n")
file(WRITE "${fixture_root}/bin/tool/café.cpp"
     "int unicode_name() { return 1; }\n")
file(WRITE "${fixture_root}/bin/tool/semi;colon.cpp"
     "int semicolon_name() { return 1; }\n")
file(WRITE "${fixture_root}/other/unrelated.cpp"
     "int unrelated() { return 1; }\n")

set(tracked_source "${fixture_root}/src/m/src/tracked.cpp")
set(new_source "${fixture_root}/bin/tool/new file.cpp")
set(unicode_source "${fixture_root}/bin/tool/café.cpp")
set(semicolon_source "${fixture_root}/bin/tool/semi;colon.cpp")
set(consumer_source "${fixture_root}/src/m/src/consumer.cpp")
set(shared_tracked_consumer_source
    "${fixture_root}/src/m/src/shared_tracked_consumer.cpp")
set(shared_untracked_consumer_source
    "${fixture_root}/bin/tool/shared_untracked_consumer.cpp")
set(ignored_consumer_source "${fixture_root}/src/m/src/ignored_consumer.cpp")
set(unrelated_source "${fixture_root}/other/unrelated.cpp")
set(new_header "${fixture_root}/src/m/include/new header.hpp")
set(shared_tracked_header "${fixture_root}/tests/include/shared_tracked.hpp")
set(shared_untracked_header "${fixture_root}/tests/include/shared new.hpp")
set(ignored_header "${fixture_root}/src/m/generated/ignored.hpp")
string(REPLACE " " "\\ " new_source_make "${new_source}")
string(REPLACE " " "\\ " new_header_make "${new_header}")
string(REPLACE " " "\\ " shared_untracked_header_make
       "${shared_untracked_header}")
set(scan_deps "${fake_bin}/clang-scan-deps")
file(WRITE "${scan_deps}" "#!/bin/sh\ncat <<'EOF'\n")
file(APPEND "${scan_deps}" "tracked.o: ${tracked_source}\n")
file(APPEND "${scan_deps}" "new.o: ${new_source_make}\n")
file(APPEND "${scan_deps}" "unicode.o: ${unicode_source}\n")
file(APPEND "${scan_deps}" "semicolon.o: ${semicolon_source}\n")
file(APPEND "${scan_deps}"
     "consumer.o: ${consumer_source} ${new_header_make}\n")
file(
 APPEND "${scan_deps}"
 "shared_tracked.o: ${shared_tracked_consumer_source} ${shared_tracked_header}\n"
)
file(
 APPEND "${scan_deps}"
 "shared_untracked.o: ${shared_untracked_consumer_source} ${shared_untracked_header_make}\n"
)
file(APPEND "${scan_deps}"
     "ignored.o: ${ignored_consumer_source} ${ignored_header}\n")
file(APPEND "${scan_deps}" "unrelated.o: ${unrelated_source}\nEOF\n")
file(CHMOD "${scan_deps}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)

set(tidy_log "${fixture_root}/tidy-args.log")
set(run_tidy "${fake_bin}/run-clang-tidy")
file(WRITE "${run_tidy}"
     "#!/bin/sh\nprintf '%s\\n' \"$@\" > '${tidy_log}'\n")
file(CHMOD "${run_tidy}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)

set(old_path "$ENV{PATH}")
set(ENV{PATH} "${fake_bin}:${old_path}")
execute_process(
 COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DBASE=HEAD
  -P "${fixture_root}/cmake/tidy_incremental.cmake"
 WORKING_DIRECTORY "${fixture_root}"
 RESULT_VARIABLE tidy_result
 OUTPUT_VARIABLE tidy_output
 ERROR_VARIABLE tidy_error
)

if(NOT tidy_result EQUAL 0)
  message(FATAL_ERROR
         "Incremental tidy fixture failed:\n${tidy_output}\n${tidy_error}")
endif()
if(NOT EXISTS "${tidy_log}")
  message(FATAL_ERROR "run-clang-tidy fixture was not invoked")
endif()
file(READ "${tidy_log}" tidy_args)

function(assert_tidy_contains needle)
  string(FIND "${tidy_args}" "${needle}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "Missing tidy input '${needle}':\n${tidy_args}")
  endif()
endfunction()
function(assert_tidy_excludes needle)
  string(FIND "${tidy_args}" "${needle}" position)
  if(NOT position EQUAL -1)
    message(FATAL_ERROR "Unexpected tidy input '${needle}':\n${tidy_args}")
  endif()
endfunction()

assert_tidy_contains("src/m/src/tracked[.]cpp$")
assert_tidy_contains("bin/tool/new file[.]cpp$")
assert_tidy_contains("bin/tool/café[.]cpp$")
assert_tidy_contains("bin/tool/semi;colon[.]cpp$")
assert_tidy_contains("src/m/src/consumer[.]cpp$")
assert_tidy_contains("src/m/src/shared_tracked_consumer[.]cpp$")
assert_tidy_contains("bin/tool/shared_untracked_consumer[.]cpp$")
assert_tidy_excludes("src/m/src/ignored_consumer[.]cpp$")
assert_tidy_excludes("other/unrelated[.]cpp$")

# A changed ordinary source with no dependency rule must fail closed instead of being silently
# skipped by incremental tidy.
set(missing_database_source "${fixture_root}/bin/tool/missing.cpp")
file(WRITE "${missing_database_source}" "int missing_database_source() { return 1; }\n")
execute_process(
 COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DBASE=HEAD
  -P "${fixture_root}/cmake/tidy_incremental.cmake"
 WORKING_DIRECTORY "${fixture_root}"
 RESULT_VARIABLE missing_source_result
 OUTPUT_VARIABLE missing_source_output
 ERROR_VARIABLE missing_source_error
)
if(NOT missing_source_result STREQUAL "1")
  message(FATAL_ERROR
          "A changed source absent from the compile database was not rejected:\n"
          "${missing_source_output}\n${missing_source_error}")
endif()
string(FIND "${missing_source_output}\n${missing_source_error}"
       "Changed source is absent from" missing_source_message)
if(missing_source_message EQUAL -1)
  message(FATAL_ERROR
          "Missing compile-database source was rejected without an actionable message:\n"
          "${missing_source_output}\n${missing_source_error}")
endif()
file(REMOVE "${missing_database_source}")

run_git(checkout -- src/m/src/tracked.cpp tests/include/shared_tracked.hpp)
file(REMOVE "${tidy_log}")
execute_process(
 COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DBASE=HEAD
  -P "${fixture_root}/cmake/tidy_incremental.cmake"
 WORKING_DIRECTORY "${fixture_root}"
 RESULT_VARIABLE untracked_only_result
 OUTPUT_VARIABLE untracked_only_output
 ERROR_VARIABLE untracked_only_error
)
if(NOT untracked_only_result EQUAL 0)
  message(
  FATAL_ERROR
  "Untracked-only tidy fixture failed:\n"
  "${untracked_only_output}\n${untracked_only_error}"
 )
endif()
file(READ "${tidy_log}" tidy_args)
assert_tidy_contains("bin/tool/new file[.]cpp$")
assert_tidy_contains("bin/tool/café[.]cpp$")
assert_tidy_contains("bin/tool/semi;colon[.]cpp$")
assert_tidy_contains("src/m/src/consumer[.]cpp$")
assert_tidy_contains("bin/tool/shared_untracked_consumer[.]cpp$")
assert_tidy_excludes("src/m/src/tracked[.]cpp$")
assert_tidy_excludes("src/m/src/shared_tracked_consumer[.]cpp$")
assert_tidy_excludes("src/m/src/ignored_consumer[.]cpp$")
assert_tidy_excludes("other/unrelated[.]cpp$")

file(WRITE "${run_tidy}" "#!/bin/sh\nexit 17\n")
file(CHMOD "${run_tidy}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
execute_process(
 COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DBASE=HEAD
  -P "${fixture_root}/cmake/tidy_incremental.cmake"
 WORKING_DIRECTORY "${fixture_root}"
 RESULT_VARIABLE failure_result
 OUTPUT_VARIABLE failure_output
 ERROR_VARIABLE failure_error
)
if(NOT failure_result STREQUAL "1")
  message(
  FATAL_ERROR
  "run-clang-tidy failure was not propagated:\n"
  "${failure_output}\n${failure_error}"
 )
endif()

# A crashing clang-scan-deps must fail closed, not look like "nothing affected".
file(WRITE "${scan_deps}" "#!/bin/sh\nexit 1\n")
file(CHMOD "${scan_deps}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
execute_process(
 COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DBASE=HEAD
  -P "${fixture_root}/cmake/tidy_incremental.cmake"
 WORKING_DIRECTORY "${fixture_root}"
 RESULT_VARIABLE scan_failure_result
 OUTPUT_VARIABLE scan_failure_output
 ERROR_VARIABLE scan_failure_error
)
string(FIND "${scan_failure_output}\n${scan_failure_error}"
       "clang-scan-deps failed" scan_failure_message)
if(NOT scan_failure_result STREQUAL "1" OR scan_failure_message EQUAL -1)
  message(
  FATAL_ERROR
  "clang-scan-deps failure was not propagated:\n"
  "${scan_failure_output}\n${scan_failure_error}"
 )
endif()

# A missing compile database must fail closed.
execute_process(
 COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${fixture_root}/build/missing"
  -DBASE=HEAD -P "${fixture_root}/cmake/tidy_incremental.cmake"
 WORKING_DIRECTORY "${fixture_root}"
 RESULT_VARIABLE missing_db_result
 OUTPUT_VARIABLE missing_db_output
 ERROR_VARIABLE missing_db_error
)
string(FIND "${missing_db_output}\n${missing_db_error}"
       "compile_commands.json" missing_db_message)
if(NOT missing_db_result STREQUAL "1" OR missing_db_message EQUAL -1)
  message(
  FATAL_ERROR
  "Missing compile database was not rejected:\n"
  "${missing_db_output}\n${missing_db_error}"
 )
endif()

# A failing git must fail closed.
execute_process(
 COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DBASE=no-such-ref
  -P "${fixture_root}/cmake/tidy_incremental.cmake"
 WORKING_DIRECTORY "${fixture_root}"
 RESULT_VARIABLE git_failure_result
 OUTPUT_VARIABLE git_failure_output
 ERROR_VARIABLE git_failure_error
)
set(ENV{PATH} "${old_path}")
if(NOT git_failure_result STREQUAL "1")
  message(
  FATAL_ERROR
  "git failure was not propagated:\n"
  "${git_failure_output}\n${git_failure_error}"
 )
endif()
string(FIND "${git_failure_output}\n${git_failure_error}" "no-such-ref" git_failure_message)
if(git_failure_message EQUAL -1)
  message(
  FATAL_ERROR
  "git failure did not come from the unknown base ref:\n"
  "${git_failure_output}\n${git_failure_error}"
 )
endif()

# A fixture .clang-tidy change must not trigger a full compile-database run.
run_git(add -- src bin tests other)
run_git(-c commit.gpgsign=false commit --quiet -m "Record source fixtures")
file(MAKE_DIRECTORY "${fixture_root}/tests/cmake/fixtures/demo/base")
file(WRITE "${fixture_root}/tests/cmake/fixtures/demo/base/.clang-tidy" "Checks: '*'\n")
file(WRITE "${run_tidy}" "#!/bin/sh\nprintf '%s\\n' \"$@\" > '${tidy_log}'\n")
file(REMOVE "${tidy_log}")
set(ENV{PATH} "${fake_bin}:${old_path}")
execute_process(
  COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DBASE=HEAD
          -P "${fixture_root}/cmake/tidy_incremental.cmake"
  WORKING_DIRECTORY "${fixture_root}"
  COMMAND_ERROR_IS_FATAL ANY
)
set(ENV{PATH} "${old_path}")
if(EXISTS "${tidy_log}")
  message(FATAL_ERROR "Fixture .clang-tidy change must not invoke run-clang-tidy")
endif()
file(REMOVE_RECURSE "${fixture_root}/tests/cmake")

# A root config-only change must run the whole database without scanning dependencies.
file(WRITE "${fixture_root}/.clang-tidy" "Checks: '*'\n")
file(REMOVE "${tidy_log}")
set(ENV{PATH} "${fake_bin}:${old_path}")
execute_process(
  COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DBASE=HEAD
          -P "${fixture_root}/cmake/tidy_incremental.cmake"
  WORKING_DIRECTORY "${fixture_root}"
  COMMAND_ERROR_IS_FATAL ANY
)
set(ENV{PATH} "${old_path}")
file(READ "${tidy_log}" tidy_args)
if(NOT tidy_args STREQUAL "-p\n${build_dir}\n-quiet\n-hide-progress\n")
  message(FATAL_ERROR "Expected a full clang-tidy run, got '${tidy_args}'")
endif()

file(REMOVE_RECURSE "${HOWDY_TEST_ROOT}")
