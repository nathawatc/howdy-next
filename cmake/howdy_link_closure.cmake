# Configure-time link-closure checks.
#
# howdy_link_closure(<target> <output-var> [<leaf>...])
#   Sets <output-var> to every target and plain link item reachable from <target> through
#   LINK_LIBRARIES and INTERFACE_LINK_LIBRARIES, unwrapping $<LINK_ONLY:...>, and
#   Each optional leaf remains in the result but its dependencies are omitted.
#   <output-var>_PARENTS to the item that first linked each entry (<root> for <target>). Any other
#   generator expression stops configuration: the closure cannot be proven without evaluating it.
#
# howdy_check_forbidden_closure(<target> RULE <id> INVARIANT <text> FIX <text> DOCS <ref>
#                               FORBIDDEN <item>... [FORBIDDEN_REGEX <regex>...])
#   Fails configuration with an actionable message when a forbidden item is in the closure.

function(howdy_link_closure target output)
  set(pending "${target}")
  set(pending_parents "<root>")
  set(closure)
  set(parents)
  while(pending)
    list(POP_FRONT pending current)
    list(POP_FRONT pending_parents current_parent)
    if(current IN_LIST closure)
      continue()
    endif()
    list(APPEND closure "${current}")
    list(APPEND parents "${current_parent}")
    if(NOT TARGET "${current}" OR current IN_LIST ARGN)
      continue()
    endif()
    get_target_property(aliased "${current}" ALIASED_TARGET)
    if(aliased)
      list(APPEND pending "${aliased}")
      list(APPEND pending_parents "${current}")
      continue()
    endif()
    set(items)
    get_target_property(type "${current}" TYPE)
    get_target_property(source_dir "${current}" SOURCE_DIR)
    if(NOT type STREQUAL "INTERFACE_LIBRARY")
      get_target_property(direct "${current}" LINK_LIBRARIES)
      if(direct)
        list(APPEND items ${direct})
      endif()
    endif()
    get_target_property(interface "${current}" INTERFACE_LINK_LIBRARIES)
    if(interface)
      list(APPEND items ${interface})
    endif()
    foreach(item IN LISTS items)
      if(item MATCHES "^::@")
        # Directory scope markers CMake adds for cross-directory target_link_libraries calls.
        continue()
      endif()
      if(item MATCHES "^\\$<LINK_ONLY:([^$<>]+)>$")
        set(item "${CMAKE_MATCH_1}")
      endif()
      if(item MATCHES "\\$<")
        # NOTICE keeps the actionable block verbatim; FATAL_ERROR would re-wrap its first line.
        message(
          NOTICE
          "HOWDY-LINK-GENEX ${source_dir}/CMakeLists.txt:1: ${current} links '${item}'\n"
          "  why:  INV-LINK-CLOSURE-001: a checked link closure must be provable at configure "
          "time\n"
          "  fix:  link the target directly or through $<LINK_ONLY:...>; move the condition "
          "into an if() around target_link_libraries\n"
          "  docs: docs/INVARIANTS.md (INV-LINK-CLOSURE-001)"
        )
        message(FATAL_ERROR "HOWDY-LINK-GENEX: link closure of ${target} is not provable")
      endif()
      list(APPEND pending "${item}")
      list(APPEND pending_parents "${current}")
    endforeach()
  endwhile()
  set(${output} "${closure}" PARENT_SCOPE)
  set(${output}_PARENTS "${parents}" PARENT_SCOPE)
endfunction()

function(howdy_check_forbidden_closure target)
  cmake_parse_arguments(
    PARSE_ARGV 1 arg "" "RULE;INVARIANT;FIX;DOCS" "FORBIDDEN;FORBIDDEN_REGEX"
  )
  foreach(required IN ITEMS RULE INVARIANT FIX DOCS)
    if(NOT DEFINED arg_${required})
      message(FATAL_ERROR "howdy_check_forbidden_closure(${target}): ${required} is required")
    endif()
  endforeach()
  if(arg_UNPARSED_ARGUMENTS OR NOT TARGET "${target}")
    message(FATAL_ERROR "Unsupported howdy_check_forbidden_closure rule: ${ARGV}")
  endif()

  howdy_link_closure("${target}" closure)
  set(messages)
  foreach(item IN LISTS closure)
    set(forbidden FALSE)
    if(item IN_LIST arg_FORBIDDEN)
      set(forbidden TRUE)
    endif()
    foreach(pattern IN LISTS arg_FORBIDDEN_REGEX)
      if(item MATCHES "${pattern}")
        set(forbidden TRUE)
      endif()
    endforeach()
    if(NOT forbidden)
      continue()
    endif()
    # Walk back to <target> so the message names the edge that brought the item in.
    set(chain "${item}")
    set(link "${item}")
    while(TRUE)
      list(FIND closure "${link}" index)
      list(GET closure_PARENTS ${index} link)
      if(link STREQUAL "<root>")
        break()
      endif()
      list(PREPEND chain "${link}")
    endwhile()
    list(LENGTH chain chain_length)
    math(EXPR linker_index "${chain_length} - 2")
    list(GET chain ${linker_index} linker)
    get_target_property(linker_dir "${linker}" SOURCE_DIR)
    string(JOIN " -> " chain_text ${chain})
    list(
      APPEND messages
      "HOWDY-${arg_RULE} ${linker_dir}/CMakeLists.txt:1: ${target} links forbidden ${item} "
      "(${chain_text})\n"
      "  why:  ${arg_INVARIANT}\n"
      "  fix:  ${arg_FIX}\n"
      "  docs: ${arg_DOCS}\n"
    )
  endforeach()
  if(messages)
    string(JOIN "" message_text ${messages})
    message(NOTICE "${message_text}")
    message(FATAL_ERROR "HOWDY-${arg_RULE}: forbidden link closure for ${target} (see above)")
  endif()
endfunction()
