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
 "${fixture_root}/ci/archlinux"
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
set(ci_source "${fixture_root}/ci/archlinux/model_pins.cpp")
file(WRITE "${ci_source}" "int main() { return 0; }\n")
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
file(APPEND "${scan_deps}" "pins.o: ${ci_source}\n")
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
set(run_tidy "${fake_bin}/clang-tidy")
file(WRITE "${run_tidy}"
     "#!/bin/sh\n"
     "[ \"$#\" = 4 ] && [ \"$1\" = -p ] || exit 2\n"
     "[ \"$2\" = '${build_dir}' ] && [ \"$3\" = -quiet ] || exit 2\n"
     "printf '%s\\n' \"$4\" >> '${tidy_log}'\n"
     "[ \"$4\" != \"$FAIL_SOURCE\" ] || exit 17\n")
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
  message(FATAL_ERROR "clang-tidy fixture was not invoked")
endif()
# Parallel invocations can arrive in any order. Check exact paths and multiplicity.
function(assert_tidy_sources)
  file(STRINGS "${tidy_log}" actual ENCODING UTF-8)
  list(LENGTH actual count)
  if(NOT count EQUAL ARGC)
    message(FATAL_ERROR "Expected ${ARGC} tidy calls, got ${count}: ${actual}")
  endif()
  foreach(name IN LISTS ARGV)
    if(NOT "${${name}}" IN_LIST actual)
      message(FATAL_ERROR "Missing tidy input '${${name}}': ${actual}")
    endif()
  endforeach()
endfunction()

set(untracked_sources
    new_source ci_source unicode_source semicolon_source consumer_source
    shared_untracked_consumer_source)
assert_tidy_sources(${untracked_sources} tracked_source shared_tracked_consumer_source)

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
assert_tidy_sources(${untracked_sources})

set(ENV{FAIL_SOURCE} "${semicolon_source}")
execute_process(
 COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DBASE=HEAD
  -P "${fixture_root}/cmake/tidy_incremental.cmake"
 WORKING_DIRECTORY "${fixture_root}"
 RESULT_VARIABLE failure_result
 OUTPUT_VARIABLE failure_output
 ERROR_VARIABLE failure_error
)
unset(ENV{FAIL_SOURCE})
if(NOT failure_result STREQUAL "1")
  message(
  FATAL_ERROR
  "clang-tidy failure was not propagated:\n"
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
run_git(add -- src bin tests ci other)
run_git(-c commit.gpgsign=false commit --quiet -m "Record source fixtures")
file(MAKE_DIRECTORY "${fixture_root}/tests/cmake/fixtures/demo/base")
file(WRITE "${fixture_root}/tests/cmake/fixtures/demo/base/.clang-tidy" "Checks: '*'\n")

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
  message(FATAL_ERROR "Fixture .clang-tidy change must not invoke clang-tidy")
endif()
file(REMOVE_RECURSE "${fixture_root}/tests/cmake")

# Both full paths must bypass the failing scanner and process each database file once.
file(WRITE "${build_dir}/compile_commands.json"
     "[\n"
     "{\"directory\":\"${fixture_root}\",\"file\":\"${unrelated_source}\"},\n"
     "{\"directory\":\"${fixture_root}/bin/tool\",\"file\":\"new file.cpp\"},\n"
     "{\"directory\":\"${fixture_root}\",\"file\":\"${unicode_source}\"},\n"
     "{\"directory\":\"${fixture_root}\",\"file\":\"${semicolon_source}\"},\n"
     "{\"directory\":\"${fixture_root}\",\"file\":\"bin/tool/semi;colon.cpp\"}\n]\n")
set(ENV{PATH} "${fake_bin}:${old_path}")
execute_process(
  COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" -DFULL=ON -DBASE=no-such-ref
          -P "${fixture_root}/cmake/tidy_incremental.cmake"
  WORKING_DIRECTORY "${fixture_root}"
  COMMAND_ERROR_IS_FATAL ANY
)
assert_tidy_sources(unrelated_source new_source unicode_source semicolon_source)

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
assert_tidy_sources(unrelated_source new_source unicode_source semicolon_source)

file(WRITE "${build_dir}/compile_commands.json" "[]\n")
foreach(full ON OFF)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${build_dir}" "-DFULL=${full}" -DBASE=HEAD
            -P "${fixture_root}/cmake/tidy_incremental.cmake"
    WORKING_DIRECTORY "${fixture_root}"
    RESULT_VARIABLE status ERROR_VARIABLE error
  )
  if(NOT status STREQUAL "1" OR NOT error MATCHES "Empty compilation database")
    message(FATAL_ERROR "Expected empty database rejection with FULL=${full}: ${error}")
  endif()
endforeach()
file(REMOVE_RECURSE "${HOWDY_TEST_ROOT}")
