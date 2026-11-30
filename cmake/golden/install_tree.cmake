# Golden generator (SCRIPT for howdy_add_golden_test): the staged install tree.
# Inputs: BUILD_DIR, STAGE_DIR, DESTINATIONS (install_destinations-<config>.txt), FIND, the
# absolute install locations named in `tokens` below, AUTH_HELPER_FILE and AUTH_HELPER_MODE.
# Sets GOLDEN_OUTPUT to sorted "<mode> <type> <path>" lines.
#
# Paths are written relative to the longest matching configured location (${HOWDY_PAM_DIR}/...)
# so one golden covers every prefix and distribution layout. Intermediate directories are
# omitted: only files, links, and directories registered with howdy_install() are listed, since
# the modes of directories CMake creates on the way follow the installer's umask.
set(tokens
  HOWDY_PAM_DIR HOWDY_HELPER_DIR HOWDY_USER_MODELS_DIR HOWDY_MODELS_DIR HOWDY_CONFIG_DIR
  HOWDY_LICENSES_DIR CMAKE_INSTALL_FULL_MANDIR CMAKE_INSTALL_FULL_LOCALEDIR
  CMAKE_INSTALL_FULL_DATADIR CMAKE_INSTALL_FULL_BINDIR CMAKE_INSTALL_PREFIX
)
foreach(required IN ITEMS BUILD_DIR STAGE_DIR DESTINATIONS FIND AUTH_HELPER_FILE
                          AUTH_HELPER_MODE ${tokens})
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "install_tree.cmake: ${required} is required")
  endif()
endforeach()
if(NOT AUTH_HELPER_MODE MATCHES "^[0-7]+$")
  message(FATAL_ERROR "install_tree.cmake: AUTH_HELPER_MODE must be octal")
endif()

file(REMOVE_RECURSE "${STAGE_DIR}")
file(MAKE_DIRECTORY "${STAGE_DIR}")
execute_process(
  COMMAND sh -c [[umask 022 && exec "$@"]] sh
          "${CMAKE_COMMAND}" -E env "DESTDIR=${STAGE_DIR}"
          "${CMAKE_COMMAND}" --install "${BUILD_DIR}"
  RESULT_VARIABLE install_result
  OUTPUT_VARIABLE install_output
  ERROR_VARIABLE install_error
)
if(NOT install_result EQUAL 0)
  message(
    FATAL_ERROR
    "Staged install failed (${install_result}):\n${install_output}\n${install_error}"
  )
endif()

file(STRINGS "${DESTINATIONS}" destination_lines)
set(registered_directories)
foreach(line IN LISTS destination_lines)
  if(line MATCHES "^D(/.*)$")
    list(APPEND registered_directories "${CMAKE_MATCH_1}")
  endif()
endforeach()

execute_process(
  COMMAND "${FIND}" "${STAGE_DIR}" -mindepth 1 -printf "%m %y %P\\n"
  RESULT_VARIABLE find_result
  OUTPUT_VARIABLE find_output
  ERROR_VARIABLE find_error
)
if(NOT find_result EQUAL 0)
  message(FATAL_ERROR "find failed on ${STAGE_DIR}: ${find_error}")
endif()

# Replaces the longest configured location that prefixes `absolute` with its ${TOKEN}.
function(tokenize absolute output)
  set(best_token "")
  set(best_length -1)
  foreach(token IN LISTS tokens)
    set(location "${${token}}")
    string(LENGTH "${location}" location_length)
    string(SUBSTRING "${absolute}" 0 ${location_length} head)
    if(location_length GREATER best_length AND head STREQUAL location)
      string(LENGTH "${absolute}" absolute_length)
      if(absolute_length EQUAL location_length)
        set(rest "")
      else()
        string(SUBSTRING "${absolute}" ${location_length} 1 separator)
        if(NOT separator STREQUAL "/" AND NOT location STREQUAL "/")
          continue()
        endif()
        string(SUBSTRING "${absolute}" ${location_length} -1 rest)
      endif()
      set(best_token "${token}")
      set(best_length ${location_length})
      set(best_rest "${rest}")
    endif()
  endforeach()
  if(best_token STREQUAL "")
    message(FATAL_ERROR "install_tree.cmake: ${absolute} is outside every configured location")
  endif()
  set(${output} "\${${best_token}}${best_rest}" PARENT_SCOPE)
endfunction()

set(entries)
string(REGEX REPLACE "\n$" "" find_output "${find_output}")
string(REPLACE "\n" ";" find_lines "${find_output}")
foreach(line IN LISTS find_lines)
  if(NOT line MATCHES "^([0-7]+) ([a-z]) (.+)$")
    message(FATAL_ERROR "install_tree.cmake: unexpected find output '${line}'")
  endif()
  set(mode "${CMAKE_MATCH_1}")
  set(type "${CMAKE_MATCH_2}")
  set(absolute "/${CMAKE_MATCH_3}")
  if(type STREQUAL "d" AND NOT absolute IN_LIST registered_directories)
    continue()
  endif()
  if(absolute STREQUAL AUTH_HELPER_FILE AND mode STREQUAL AUTH_HELPER_MODE)
    # Setuid is a configure option (HOWDY_INSTALL_AUTH_HELPER_SETUID); the configured mode is
    # checked by native-howdy-install-layout, so record that it matched rather than its value.
    set(mode "\${AUTH_HELPER_MODE}")
  else()
    string(LENGTH "${mode}" mode_length)
    if(mode_length LESS 4)
      string(REPEAT "0" 4 zeros)
      math(EXPR pad "4 - ${mode_length}")
      string(SUBSTRING "${zeros}" 0 ${pad} padding)
      set(mode "${padding}${mode}")
    endif()
  endif()
  tokenize("${absolute}" relative)
  list(APPEND entries "${relative}\t${mode} ${type} ${relative}")
endforeach()
list(SORT entries)

set(GOLDEN_OUTPUT "")
foreach(entry IN LISTS entries)
  string(REGEX REPLACE "^[^\t]*\t" "" entry "${entry}")
  string(APPEND GOLDEN_OUTPUT "${entry}\n")
endforeach()
