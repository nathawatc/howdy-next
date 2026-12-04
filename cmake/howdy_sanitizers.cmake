# HOWDY_SANITIZE: sanitizers compiled into every target, as a list of "address" and "undefined".
# The asan preset sets both. Errors abort instead of recovering, so a finding fails its test.
#
# pam_howdy is instrumented too: its static libraries are, and a module cannot link instrumented
# objects without the runtime. Tests that cannot run with sanitizers carry the no-sanitizer label,
# which the asan test preset excludes.
set(HOWDY_SANITIZE "" CACHE STRING "Sanitizers for every target: address, undefined, or both")

function(howdy_enable_sanitizers)
  if(HOWDY_SANITIZE STREQUAL "")
    return()
  endif()
  foreach(sanitizer IN LISTS HOWDY_SANITIZE)
    if(NOT sanitizer MATCHES "^(address|undefined)$")
      message(FATAL_ERROR "HOWDY_SANITIZE accepts address and undefined, not '${sanitizer}'")
    endif()
  endforeach()
  string(JOIN "," sanitizers ${HOWDY_SANITIZE})
  add_compile_options(
    "-fsanitize=${sanitizers}" -fno-omit-frame-pointer -fno-sanitize-recover=all
  )
  if("undefined" IN_LIST HOWDY_SANITIZE)
    # GCC's null-pointer checks make comparing the address of a constexpr array element with
    # nullptr non-constant, which breaks static_asserts over the option and metric tables
    # (UPS-004). Clang keeps them.
    add_compile_options(
      "$<$<CXX_COMPILER_ID:GNU>:-fno-sanitize=null,nonnull-attribute,returns-nonnull-attribute>"
    )
  endif()
  add_link_options("-fsanitize=${sanitizers}")
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # Clang defaults to static sanitizer runtimes and omits them from shared/module libraries
    # (pam_howdy.so), which conflicts with --no-undefined. Link the shared sanitizer runtime
    # consistently across all targets and record its runtime directory in RPATH so built
    # binaries resolve it without extra environment variables.
    add_link_options("-shared-libsan")
    execute_process(
      COMMAND "${CMAKE_CXX_COMPILER}" --print-runtime-dir
      OUTPUT_VARIABLE howdy_clang_rt_dir
      OUTPUT_STRIP_TRAILING_WHITESPACE
      RESULT_VARIABLE howdy_clang_rt_result
    )
    if(howdy_clang_rt_result EQUAL 0 AND IS_DIRECTORY "${howdy_clang_rt_dir}")
      add_link_options("LINKER:-rpath,${howdy_clang_rt_dir}")
    endif()
  endif()
endfunction()
