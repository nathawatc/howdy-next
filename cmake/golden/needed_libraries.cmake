# Golden generator (SCRIPT for howdy_add_golden_test): the DT_NEEDED libraries of one ELF file.
# Inputs: READELF, BINARY. Sets GOLDEN_OUTPUT.
#
# Version suffixes are stripped (libfoo.so.6 -> libfoo.so) so distributions agree, and the C/C++
# toolchain runtime is omitted: whether GCC or Clang leaves libm or libgcc_s in DT_NEEDED is a
# compiler choice, not a dependency this project declares.
foreach(required IN ITEMS READELF BINARY)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "needed_libraries.cmake: ${required} is required")
  endif()
endforeach()
if(NOT EXISTS "${BINARY}")
  message(FATAL_ERROR "needed_libraries.cmake: ${BINARY} does not exist")
endif()

execute_process(
  COMMAND "${READELF}" --dynamic --wide "${BINARY}"
  RESULT_VARIABLE readelf_result
  OUTPUT_VARIABLE readelf_output
  ERROR_VARIABLE readelf_error
)
if(NOT readelf_result EQUAL 0)
  message(FATAL_ERROR "readelf failed on ${BINARY}: ${readelf_error}")
endif()

set(toolchain_runtime
  libc.so libm.so libstdc++.so libgcc_s.so libc++.so libc++abi.so libunwind.so
  libpthread.so libdl.so librt.so
)
# Dependencies some distributions ship only as static archives: Nix links yyjson statically, Arch
# dynamically (UPS-005). Their presence says nothing about the code, so they are left out.
set(linkage_varies libyyjson.so)
set(needed)
string(REPLACE "\n" ";" readelf_lines "${readelf_output}")
foreach(line IN LISTS readelf_lines)
  if(line MATCHES "\\(NEEDED\\)[ \t]+Shared library: \\[([^]]+)\\]")
    string(REGEX REPLACE "\\.so(\\.[0-9]+)+$" ".so" library "${CMAKE_MATCH_1}")
    if(NOT library IN_LIST toolchain_runtime AND NOT library IN_LIST linkage_varies
       AND NOT library MATCHES "^ld-linux")
      list(APPEND needed "${library}")
    endif()
  endif()
endforeach()
list(REMOVE_DUPLICATES needed)
list(SORT needed)

cmake_path(GET BINARY FILENAME binary_name)
set(GOLDEN_OUTPUT
    "# ${binary_name}: DT_NEEDED, version suffixes stripped, C/C++ runtime and "
    "distribution-dependent linkage omitted\n")
foreach(library IN LISTS needed)
  string(APPEND GOLDEN_OUTPUT "${library}\n")
endforeach()
