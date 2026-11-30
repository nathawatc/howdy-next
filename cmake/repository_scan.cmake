# Shared helpers for the repository rule checks (cmake/module_boundaries.cmake and
# cmake/invariant_registry.cmake). Script mode only.
#
# File contents are matched as whole strings, not as CMake lists: source lines contain ';', '[' and
# ']', which list operations treat as separators or brackets. howdy_scan_encode() replaces them
# with ASCII control characters before any list operation, and howdy_scan_decode() restores them
# for messages.

string(ASCII 29 HOWDY_SCAN_SEMICOLON)
string(ASCII 30 HOWDY_SCAN_OPEN_BRACKET)
string(ASCII 31 HOWDY_SCAN_CLOSE_BRACKET)

# Top-level directories that hold tracked sources; build trees, caches, editor state and vendored
# code stay out of every scan.
set(HOWDY_SCAN_ROOTS .agents .github bin ci cmake completions docs nix src tests tools)

# Fixture trees hold deliberate violations for the rule tests themselves.
set(HOWDY_SCAN_EXCLUDE_REGEX "^tests/cmake/(fixtures|[^/]*_fixture)/")

function(howdy_scan_encode text output)
  string(REPLACE ";" "${HOWDY_SCAN_SEMICOLON}" text "${text}")
  string(REPLACE "[" "${HOWDY_SCAN_OPEN_BRACKET}" text "${text}")
  string(REPLACE "]" "${HOWDY_SCAN_CLOSE_BRACKET}" text "${text}")
  set(${output} "${text}" PARENT_SCOPE)
endfunction()

function(howdy_scan_decode text output)
  string(REPLACE "${HOWDY_SCAN_SEMICOLON}" ";" text "${text}")
  string(REPLACE "${HOWDY_SCAN_OPEN_BRACKET}" "[" text "${text}")
  string(REPLACE "${HOWDY_SCAN_CLOSE_BRACKET}" "]" text "${text}")
  set(${output} "${text}" PARENT_SCOPE)
endfunction()

# Sets <output> to every scanned file under <root>, relative to it and sorted.
function(howdy_scan_files root output)
  set(files)
  file(GLOB top_level_files LIST_DIRECTORIES false RELATIVE "${root}" "${root}/*" "${root}/.*")
  list(APPEND files ${top_level_files})
  foreach(directory IN LISTS HOWDY_SCAN_ROOTS)
    if(IS_DIRECTORY "${root}/${directory}")
      file(GLOB_RECURSE nested LIST_DIRECTORIES false RELATIVE "${root}"
           "${root}/${directory}/*")
      list(APPEND files ${nested})
    endif()
  endforeach()
  list(FILTER files EXCLUDE REGEX "${HOWDY_SCAN_EXCLUDE_REGEX}")
  list(SORT files)
  set(${output} "${files}" PARENT_SCOPE)
endfunction()

# Reads <file> and sets <output> to its encoded contents, ending in a newline.
function(howdy_scan_read file output)
  file(READ "${file}" text)
  howdy_scan_encode("${text}" text)
  if(NOT text MATCHES "\n$")
    string(APPEND text "\n")
  endif()
  set(${output} "${text}" PARENT_SCOPE)
endfunction()

# Sets <output> to "<line-number>:<encoded line>" for every line of encoded <text> matching
# <regex>. Each line is matched with one space added at each end, so a pattern can bound a word
# with [^A-Za-z0-9_] at the start or end of a line; <regex> must not use ^, $ or match a newline.
function(howdy_scan_lines text regex output)
  set(results)
  string(REPLACE "\n" " \n " text " ${text}")
  string(REGEX REPLACE " $" "" text "${text}")
  string(REGEX MATCHALL "[^\n]*(${regex})[^\n]*\n" matches "${text}")
  set(offset 0)
  set(line 1)
  foreach(match IN LISTS matches)
    string(SUBSTRING "${text}" ${offset} -1 rest)
    string(FIND "${rest}" "${match}" position)
    # MATCHALL only returns whole lines, so the first full-line occurrence is this match.
    while(position GREATER 0)
      math(EXPR before "${position} - 1")
      string(SUBSTRING "${rest}" ${before} 1 previous)
      if(previous STREQUAL "\n")
        break()
      endif()
      math(EXPR skip "${position} + 1")
      string(SUBSTRING "${rest}" ${skip} -1 tail)
      string(FIND "${tail}" "${match}" next)
      if(next EQUAL -1)
        message(FATAL_ERROR "howdy_scan_lines lost track of a match")
      endif()
      math(EXPR position "${skip} + ${next}")
    endwhile()
    string(SUBSTRING "${rest}" 0 ${position} skipped)
    string(REGEX MATCHALL "\n" newlines "${skipped}")
    list(LENGTH newlines newline_count)
    math(EXPR line "${line} + ${newline_count}")
    string(REGEX REPLACE "^ (.*) \n$" "\\1" content "${match}")
    list(APPEND results "${line}:${content}")
    string(LENGTH "${match}" match_length)
    math(EXPR offset "${offset} + ${position} + ${match_length}")
    math(EXPR line "${line} + 1")
  endforeach()
  set(${output} "${results}" PARENT_SCOPE)
endfunction()

# Splits encoded <text> into <output>, one element per line, empty lines kept.
function(howdy_scan_split_lines text output)
  string(REGEX REPLACE "\n$" "" text "${text}")
  string(REPLACE "\n" ";" lines "${text}")
  set(${output} "${lines}" PARENT_SCOPE)
endfunction()

# Prints one finding in the repository's actionable format and appends it to <counter>.
function(howdy_scan_report counter rule location what why fix docs)
  howdy_scan_decode("${what}" what)
  message(NOTICE "HOWDY-${rule} ${location}: ${what}\n  why:  ${why}\n  fix:  ${fix}\n"
                 "  docs: ${docs}")
  math(EXPR count "${${counter}} + 1")
  set(${counter} ${count} PARENT_SCOPE)
endfunction()

# Sets <output> to the IDs in the Invariants table of <root>/docs/INVARIANTS.md.
function(howdy_registry_ids root output)
  set(ids)
  set(registry "${root}/docs/INVARIANTS.md")
  if(EXISTS "${registry}")
    file(READ "${registry}" text)
    string(REGEX MATCHALL "\n\\| (INV-[A-Z0-9][A-Z0-9-]*|UPS-[0-9][0-9][0-9]) +\\|" rows "${text}")
    foreach(row IN LISTS rows)
      string(REGEX REPLACE "^\n\\| ([^ ]+) +\\|$" "\\1" id "${row}")
      list(APPEND ids "${id}")
    endforeach()
  endif()
  set(${output} "${ids}" PARENT_SCOPE)
endfunction()
