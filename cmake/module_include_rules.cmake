# Index the configured first-party edges and classify each public header by its owning module.
function(howdy_load_module_graph)
  if(NOT DEFINED MODULE_GRAPH OR NOT EXISTS "${MODULE_GRAPH}")
    message(FATAL_ERROR "module_boundaries.cmake: MODULE_GRAPH must name the configured graph")
  endif()
  file(READ "${MODULE_GRAPH}" graph)
  string(JSON count LENGTH "${graph}" modules)
  set(index 0)
  while(index LESS count)
    string(JSON name GET "${graph}" modules ${index} name)
    string(JSON kind GET "${graph}" modules ${index} kind)
    set(module_kind_${name} "${kind}" PARENT_SCOPE)
    foreach(key IN ITEMS deps public_deps)
      string(JSON count_deps LENGTH "${graph}" modules ${index} ${key})
      set(dependencies)
      set(dep 0)
      while(dep LESS count_deps)
        string(JSON dependency GET "${graph}" modules ${index} ${key} ${dep})
        list(APPEND dependencies "${dependency}")
        math(EXPR dep "${dep} + 1")
      endwhile()
      set(module_${key}_${name} "${dependencies}" PARENT_SCOPE)
    endforeach()
    math(EXPR index "${index} + 1")
  endwhile()
endfunction()

function(howdy_module_reachable module key output)
  set(queue ${module_${key}_${module}})
  set(visited)
  while(queue)
    list(POP_FRONT queue dependency)
    if(NOT dependency IN_LIST visited)
      list(APPEND visited "${dependency}")
      list(APPEND queue ${module_public_deps_${dependency}})
    endif()
  endwhile()
  set(${output} "${visited}" PARENT_SCOPE)
endfunction()

function(howdy_check_module_includes path text module)
  cmake_path(GET path PARENT_PATH file_directory)
  set(is_public_header FALSE)
  if(path MATCHES "^src/[^/]+/include/")
    set(is_public_header TRUE)
    set(edge public_deps)
    set(deps_field PUBLIC_DEPS)
  else()
    set(edge deps)
    set(deps_field PRIVATE_DEPS)
  endif()
  set(direct "${module_${edge}_${module}}")
  set(reachable_resolved FALSE)
  howdy_scan_lines("${text}" "[ \t]*#[ \t]*include[ \t]*[\"<][A-Za-z0-9_]+" includes)
  foreach(hit IN LISTS includes)
    if(NOT hit MATCHES "^([0-9]+):[ \t]*#[ \t]*include[ \t]*([\"<])([^\">]+)[\">]")
      continue()
    endif()
    set(line "${CMAKE_MATCH_1}")
    set(delimiter "${CMAKE_MATCH_2}")
    set(header "${CMAKE_MATCH_3}")

    # Public headers must never depend on private headers under src/. Quoted includes search the
    # including file's directory first; angle-bracket includes search only include directories.
    if(is_public_header)
      set(resolves_public FALSE)
      if(EXISTS "${root}/src/${module}/include/${header}")
        set(resolves_public TRUE)
      elseif(delimiter STREQUAL "\"" AND EXISTS "${root}/${file_directory}/${header}")
        set(resolves_public TRUE)
      endif()
      if(NOT resolves_public AND EXISTS "${root}/src/${module}/src/${header}")
        howdy_scan_report(
          findings PUB-PRIVATE "${path}:${line}"
          "public header includes private header '${header}'"
          "INV-MOD-001: public headers under include/ may only include public headers"
          "move shared declarations to src/${module}/include/${module}/ or keep the include in src/"
          "docs/INVARIANTS.md (INV-MOD-001)")
        continue()
      endif()
    endif()

    if(header STREQUAL "howdy/version.hpp")
      set(owner version)
    elseif(header MATCHES "^([a-z_][a-z0-9_]*)/")
      set(owner "${CMAKE_MATCH_1}")
    else()
      continue()
    endif()

    if(owner STREQUAL module)
      continue()
    endif()
    if(NOT DEFINED module_kind_${owner})
      continue()
    endif()

    # Reject cross-module includes targeting another module's private src/ tree.
    if(NOT EXISTS "${root}/src/${owner}/include/${header}"
       AND EXISTS "${root}/src/${owner}/src/${header}")
      howdy_scan_report(
        findings PUB-PRIVATE "${path}:${line}"
        "includes private header '${header}' from module '${owner}'"
        "INV-MOD-001: private headers stay with their owning module"
        "include only public headers under src/${owner}/include/"
        "docs/INVARIANTS.md (INV-MOD-001)")
      continue()
    endif()

    if(owner IN_LIST direct)
      continue()
    endif()
    if(NOT is_public_header
       AND ((delimiter STREQUAL "\"" AND EXISTS "${root}/${file_directory}/${header}")
            OR EXISTS "${root}/src/${module}/src/${header}"))
      continue()
    endif()
    if(NOT reachable_resolved)
      howdy_module_reachable("${module}" "${edge}" reachable)
      set(reachable_resolved TRUE)
    endif()
    if(owner IN_LIST reachable)
      set(rule INC-TRANSITIVE)
      set(reason "it is available through a transitive public dependency")
    else()
      set(rule INC-CLOSURE)
      set(reason "it is outside the declared include closure")
    endif()
    howdy_scan_report(
      findings "${rule}" "${path}:${line}" "'${header}' is missing a direct dependency"
      "INV-MOD-001: ${reason}"
      "add the ${owner} target to ${deps_field} in src/${module}/CMakeLists.txt"
      "docs/INVARIANTS.md (INV-MOD-001)")
  endforeach()
  set(findings "${findings}" PARENT_SCOPE)
endfunction()
