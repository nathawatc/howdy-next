# One folder, one module, one target.
#
# howdy_add_module(<name> KIND <pure|domain|os_boundary|interface> TIER <1|2>
#                  [TARGET <target>] [SOURCES <file>...] [PUBLIC_DEPS <dep>...]
#                  [PRIVATE_DEPS <dep>...] [TIER2_PATHS <path>...] [PIC])
#   Creates the module's target (howdy_<name> unless TARGET is given) from src/<name>: a STATIC
#   library when SOURCES are given, else INTERFACE. include/ is the PUBLIC include directory and
#   src/ the PRIVATE one, so a module sees another only by linking it. KIND and TIER are checked by
#   howdy_finalize_modules() and recorded in module_graph.json; TIER2_PATHS lists files inside a
#   Tier 1 module that review as Tier 2. PIC builds position-independent code, required of every
#   static library pam_howdy links.
#
# howdy_add_module_testing(<name> [SOURCES <file>...] [PUBLIC_DEPS <dep>...])
#   Creates howdy_<name>_testing from src/<name>/testing: the module's cross-module test seam.
#   testing/include/ is PUBLIC; its sources also see the module's private src/, because a seam
#   reaches what production code cannot. Only test targets may link it (INV-TEST-001).
#
# howdy_add_module_fuzzer(<module> <target> SOURCES <file>... [DEPS <dep>...])
#   Builds the entry and production units together for coverage, separate from the module archive.
#   The replay test and module cover ordinary linting (INV-TIDY-001).
#
# Targets that still use the transitional include roots (howdy_configure_native_target) are marked
# HOWDY_LEGACY_TARGET until their module is converted.

function(howdy_add_module name)
  cmake_parse_arguments(
    PARSE_ARGV 1 arg "PIC" "KIND;TIER;TARGET" "SOURCES;PUBLIC_DEPS;PRIVATE_DEPS;TIER2_PATHS"
  )
  if(arg_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "howdy_add_module(${name}): unexpected arguments ${arg_UNPARSED_ARGUMENTS}")
  endif()
  if(NOT arg_KIND MATCHES "^(pure|domain|os_boundary|interface)$")
    message(FATAL_ERROR "howdy_add_module(${name}): KIND must be pure, domain, os_boundary or "
                        "interface, not '${arg_KIND}'")
  endif()
  if(NOT arg_TIER MATCHES "^[12]$")
    message(FATAL_ERROR "howdy_add_module(${name}): TIER must be 1 or 2")
  endif()
  set(target "howdy_${name}")
  if(arg_TARGET)
    set(target "${arg_TARGET}")
  endif()
  set(module_dir "${PROJECT_SOURCE_DIR}/src/${name}")

  if(arg_SOURCES)
    add_library(${target} STATIC ${arg_SOURCES})
    howdy_configure_common_target(${target})
    if(IS_DIRECTORY "${module_dir}/include")
      target_include_directories(${target} PUBLIC "${module_dir}/include")
    endif()
    if(IS_DIRECTORY "${module_dir}/src")
      target_include_directories(${target} PRIVATE "${module_dir}/src")
    endif()
    if(arg_PUBLIC_DEPS)
      target_link_libraries(${target} PUBLIC ${arg_PUBLIC_DEPS})
    endif()
    if(arg_PRIVATE_DEPS)
      target_link_libraries(${target} PRIVATE ${arg_PRIVATE_DEPS})
    endif()
    if(arg_PIC)
      set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
  else()
    if(arg_PRIVATE_DEPS)
      message(FATAL_ERROR "howdy_add_module(${name}): an INTERFACE module has no PRIVATE_DEPS")
    endif()
    add_library(${target} INTERFACE)
    if(IS_DIRECTORY "${module_dir}/include")
      target_include_directories(${target} INTERFACE "${module_dir}/include")
    endif()
    if(arg_PUBLIC_DEPS)
      target_link_libraries(${target} INTERFACE ${arg_PUBLIC_DEPS})
    endif()
  endif()
  set_target_properties(
    ${target} PROPERTIES HOWDY_MODULE "${name}" HOWDY_MODULE_KIND "${arg_KIND}"
                         HOWDY_MODULE_TIER "${arg_TIER}"
                         HOWDY_MODULE_TIER2_PATHS "${arg_TIER2_PATHS}"
  )
  set_property(GLOBAL APPEND PROPERTY HOWDY_MODULES "${name}")
  set_property(GLOBAL PROPERTY "HOWDY_MODULE_TARGET_${name}" "${target}")
endfunction()

function(howdy_add_module_testing name)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "SOURCES;PUBLIC_DEPS")
  if(arg_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "howdy_add_module_testing(${name}): unexpected arguments "
                        "${arg_UNPARSED_ARGUMENTS}")
  endif()
  get_property(module_target GLOBAL PROPERTY "HOWDY_MODULE_TARGET_${name}")
  if(NOT module_target)
    message(FATAL_ERROR "howdy_add_module_testing(${name}): call howdy_add_module(${name}) first")
  endif()
  set(target "howdy_${name}_testing")
  set(module_dir "${PROJECT_SOURCE_DIR}/src/${name}")
  if(arg_SOURCES)
    add_library(${target} STATIC ${arg_SOURCES})
    howdy_configure_common_target(${target})
    target_include_directories(
      ${target} PUBLIC "${module_dir}/testing/include" PRIVATE "${module_dir}/src"
    )
    target_link_libraries(${target} PUBLIC ${module_target} ${arg_PUBLIC_DEPS})
  else()
    add_library(${target} INTERFACE)
    target_include_directories(${target} INTERFACE "${module_dir}/testing/include")
    target_link_libraries(${target} INTERFACE ${module_target} ${arg_PUBLIC_DEPS})
  endif()
endfunction()

function(howdy_add_module_fuzzer name target)
  cmake_parse_arguments(PARSE_ARGV 2 arg "" "" "SOURCES;DEPS")
  get_property(module_target GLOBAL PROPERTY "HOWDY_MODULE_TARGET_${name}")
  if(NOT module_target OR NOT arg_SOURCES OR arg_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "howdy_add_module_fuzzer(${name} ${target}): expected a module and sources")
  endif()
  set(module_dir "${PROJECT_SOURCE_DIR}/src/${name}")
  add_executable(${target} ${arg_SOURCES})
  howdy_configure_common_target(${target})
  target_include_directories(
    ${target} PRIVATE "${module_dir}/include" "${module_dir}/src"
                      "${module_dir}/tests/include" "${PROJECT_SOURCE_DIR}/tests/include"
  )
  target_link_libraries(${target} PRIVATE ${arg_DEPS})
  target_compile_options(${target} PRIVATE "${HOWDY_FUZZER_SANITIZER_FLAGS}")
  target_link_options(${target} PRIVATE "${HOWDY_FUZZER_SANITIZER_FLAGS}")
  set_target_properties(
    ${target} PROPERTIES HOWDY_SKIP_COMPILE_COMMANDS ON
                         RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fuzzers"
  )
endfunction()

# Prints one configure finding in the actionable format and remembers that one occurred.
function(howdy_module_finding rule location what why fix docs)
  message(NOTICE "HOWDY-${rule} ${location}: ${what}\n  why:  ${why}\n  fix:  ${fix}\n"
                 "  docs: ${docs}")
  set_property(GLOBAL PROPERTY HOWDY_MODULE_FINDINGS TRUE)
endfunction()

# Every build-system target defined in `directory` or below.
function(howdy_targets_below directory output)
  set(targets)
  set(pending "${directory}")
  while(pending)
    list(POP_FRONT pending current)
    get_property(subdirectories DIRECTORY "${current}" PROPERTY SUBDIRECTORIES)
    list(APPEND pending ${subdirectories})
    get_property(current_targets DIRECTORY "${current}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS current_targets)
      get_target_property(target_dir ${target} SOURCE_DIR)
      list(APPEND targets "${target}|${target_dir}")
    endforeach()
  endwhile()
  set(${output} "${targets}" PARENT_SCOPE)
endfunction()

# Checks the module graph once every target exists, and writes module_graph.json.
function(howdy_finalize_modules)
  get_property(modules GLOBAL PROPERTY HOWDY_MODULES)
  set(module_targets)
  foreach(module IN LISTS modules)
    get_property(target GLOBAL PROPERTY "HOWDY_MODULE_TARGET_${module}")
    list(APPEND module_targets "${target}")
  endforeach()

  # (a) Every library under src/ outside a tests/ directory is a module or a marked legacy target.
  set(src_targets)
  get_property(top_directories DIRECTORY "${PROJECT_SOURCE_DIR}" PROPERTY SUBDIRECTORIES)
  if("${PROJECT_SOURCE_DIR}/src" IN_LIST top_directories)
    howdy_targets_below("${PROJECT_SOURCE_DIR}/src" src_targets)
  endif()
  foreach(entry IN LISTS src_targets)
    string(REGEX REPLACE "\\|.*$" "" target "${entry}")
    string(REGEX REPLACE "^[^|]*\\|" "" target_dir "${entry}")
    get_target_property(type ${target} TYPE)
    file(RELATIVE_PATH relative_dir "${PROJECT_SOURCE_DIR}" "${target_dir}")
    # Test seams (<module>_testing) and compile_commands mirrors belong to their module.
    if(NOT type MATCHES "^(STATIC_LIBRARY|OBJECT_LIBRARY|INTERFACE_LIBRARY|MODULE_LIBRARY)$"
       OR relative_dir MATCHES "/tests(/|$)" OR target MATCHES "(_testing|__compile_commands)$")
      continue()
    endif()
    get_target_property(legacy ${target} HOWDY_LEGACY_TARGET)
    if(NOT target IN_LIST module_targets AND NOT legacy)
      howdy_module_finding(
        UNMANAGED-TARGET "${relative_dir}/CMakeLists.txt:1" "${target} is not a module"
        "INV-MOD-002: each src/ folder is one module target made by howdy_add_module"
        "create it with howdy_add_module() in its module's CMakeLists.txt"
        "docs/INVARIANTS.md (INV-MOD-002)")
    endif()
  endforeach()

  # Direct module dependencies, for the cycle and purity checks and the graph.
  foreach(module IN LISTS modules)
    get_property(target GLOBAL PROPERTY "HOWDY_MODULE_TARGET_${module}")
    howdy_link_closure(${target} closure)
    set(closure_${module} "${closure}")
    set(direct)
    get_target_property(type ${target} TYPE)
    set(link_properties INTERFACE_LINK_LIBRARIES)
    if(NOT type STREQUAL "INTERFACE_LIBRARY")
      list(APPEND link_properties LINK_LIBRARIES)
    endif()
    foreach(property IN LISTS link_properties)
      get_target_property(items ${target} ${property})
      foreach(item IN LISTS items)
        string(REGEX REPLACE "^\\$<LINK_ONLY:(.*)>$" "\\1" item "${item}")
        if(TARGET "${item}")
          get_target_property(dependency_module "${item}" HOWDY_MODULE)
          if(dependency_module AND NOT dependency_module STREQUAL module)
            list(APPEND direct "${dependency_module}")
          endif()
        endif()
      endforeach()
    endforeach()
    list(REMOVE_DUPLICATES direct)
    set(deps_${module} "${direct}")
  endforeach()

  foreach(module IN LISTS modules)
    get_property(target GLOBAL PROPERTY "HOWDY_MODULE_TARGET_${module}")
    get_target_property(kind ${target} HOWDY_MODULE_KIND)
    howdy_check_forbidden_closure(
      ${target} RULE TESTING-LINK
      INVARIANT "INV-TEST-001: production targets never link a *_testing seam"
      FIX "link the *_testing target only from tests" DOCS "docs/INVARIANTS.md (INV-TEST-001)"
      FORBIDDEN_REGEX "_testing$"
    )
    # (b) No module reaches itself through other modules.
    foreach(dependency IN LISTS deps_${module})
      get_property(dependency_target GLOBAL PROPERTY "HOWDY_MODULE_TARGET_${dependency}")
      if(target IN_LIST closure_${dependency})
        howdy_module_finding(
          LAYER "src/${module}/CMakeLists.txt:1" "${module} and ${dependency} depend on each other"
          "INV-MOD-002: the module graph is acyclic"
          "move the shared contract down into a module both can link"
          "docs/INVARIANTS.md (INV-MOD-002)")
      endif()
    endforeach()
    # (f) A pure or interface module links only pure and interface modules, and no legacy target.
    if(kind MATCHES "^(pure|interface)$")
      foreach(item IN LISTS closure_${module})
        if(NOT TARGET "${item}" OR item STREQUAL target)
          continue()
        endif()
        get_target_property(item_kind "${item}" HOWDY_MODULE_KIND)
        get_target_property(item_legacy "${item}" HOWDY_LEGACY_TARGET)
        if(item_legacy OR (item_kind AND NOT item_kind MATCHES "^(pure|interface)$"))
          howdy_module_finding(
            LAYER "src/${module}/CMakeLists.txt:1"
            "${kind} module ${module} links ${item} (${item_kind})"
            "INV-MOD-003: pure modules never reach the operating system, even through a dependency"
            "move what ${module} needs into base, or make ${module} a domain module"
            "docs/INVARIANTS.md (INV-MOD-003)")
        endif()
      endforeach()
    endif()
    # Compare uses the OpenCV interface exported by vision (INV-MOD-004).
    set(opencv_closure ${closure_${module}})
    if(module STREQUAL "compare")
      howdy_link_closure(${target} opencv_closure howdy_vision)
    endif()
    if(("howdy_opencv" IN_LIST opencv_closure OR "PkgConfig::OPENCV5" IN_LIST opencv_closure)
       AND NOT module MATCHES "^(vision|cli)$")
      howdy_module_finding(
        LAYER "src/${module}/CMakeLists.txt:1" "${module} links howdy_opencv"
        "INV-MOD-004: Vision and cli own the OpenCV dependency. Compare reaches it through vision"
        "move the OpenCV-facing code into vision" "docs/INVARIANTS.md (INV-MOD-004)")
    endif()
  endforeach()

  # (d) Everything linked into the PAM module is position-independent.
  if(TARGET pam_howdy)
    howdy_link_closure(pam_howdy pam_closure)
    foreach(item IN LISTS pam_closure)
      if(NOT TARGET "${item}")
        continue()
      endif()
      get_target_property(type "${item}" TYPE)
      get_target_property(imported "${item}" IMPORTED)
      if(type MATCHES "^(STATIC_LIBRARY|OBJECT_LIBRARY)$" AND NOT imported)
        get_target_property(pic "${item}" POSITION_INDEPENDENT_CODE)
        if(NOT pic)
          howdy_module_finding(
            PIC "CMakeLists.txt:1" "${item} is linked into pam_howdy without PIC"
            "INV-PAM-ISO-001: pam_howdy is a shared object, so its static closure is PIC"
            "set POSITION_INDEPENDENT_CODE on ${item}" "docs/INVARIANTS.md (INV-PAM-ISO-001)")
        endif()
      endif()
    endforeach()
  endif()

  # (h) The module graph, read by cmake/verify_tier.cmake for review tiers.
  set(json "{\"modules\":[]}")
  set(index 0)
  foreach(module IN LISTS modules)
    get_property(target GLOBAL PROPERTY "HOWDY_MODULE_TARGET_${module}")
    get_target_property(kind ${target} HOWDY_MODULE_KIND)
    get_target_property(tier ${target} HOWDY_MODULE_TIER)
    get_target_property(tier2_paths ${target} HOWDY_MODULE_TIER2_PATHS)
    set(entry "{}")
    string(JSON entry SET "${entry}" name "\"${module}\"")
    string(JSON entry SET "${entry}" target "\"${target}\"")
    string(JSON entry SET "${entry}" kind "\"${kind}\"")
    string(JSON entry SET "${entry}" tier "${tier}")
    set(paths_json "[]")
    set(path_index 0)
    foreach(path IN LISTS tier2_paths)
      string(JSON paths_json SET "${paths_json}" ${path_index} "\"src/${module}/${path}\"")
      math(EXPR path_index "${path_index} + 1")
    endforeach()
    string(JSON entry SET "${entry}" tier2_paths "${paths_json}")
    set(deps_json "[]")
    set(dep_index 0)
    foreach(dependency IN LISTS deps_${module})
      string(JSON deps_json SET "${deps_json}" ${dep_index} "\"${dependency}\"")
      math(EXPR dep_index "${dep_index} + 1")
    endforeach()
    string(JSON entry SET "${entry}" deps "${deps_json}")
    string(JSON json SET "${json}" modules ${index} "${entry}")
    math(EXPR index "${index} + 1")
  endforeach()
  file(WRITE "${PROJECT_BINARY_DIR}/module_graph.json" "${json}\n")

  get_property(findings GLOBAL PROPERTY HOWDY_MODULE_FINDINGS)
  if(findings)
    message(FATAL_ERROR "HOWDY-MODULES: the module graph breaks the rules above")
  endif()
endfunction()
