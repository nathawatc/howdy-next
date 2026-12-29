foreach(mode IN ITEMS pass skip fail failure-first empty-reason swallowed swallowed-failure)
  add_test(NAME ${mode} COMMAND "${PROBE}" ${mode})
endforeach()
set_tests_properties(skip failure-first empty-reason swallowed PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME unregistered COMMAND "${PROBE}" skip)
add_test(NAME legacy COMMAND "${CMAKE_COMMAND}" -E echo "verification skipped: unavailable")
add_test(NAME existing-rule COMMAND "${CMAKE_COMMAND}" -E echo "fixture failure")
set_tests_properties(existing-rule PROPERTIES FAIL_REGULAR_EXPRESSION "fixture failure")
if(DEFINED BAD_PROPERTY)
  set_property(TEST skip PROPERTY "${BAD_PROPERTY}" "${BAD_VALUE}")
endif()

# Run the real renderer check against isolated PATHs, independent of installed tools.
function(renderer_case name tool script)
  set(dir "${CMAKE_CURRENT_BINARY_DIR}/${name}")
  file(REMOVE_RECURSE "${dir}")
  file(MAKE_DIRECTORY "${dir}")
  file(WRITE "${dir}/howdy.1" "HOWDY(1)\n")
  file(WRITE "${dir}/howdy.ini.5" "HOWDY.INI(5)\n")
  file(WRITE "${dir}/pam_howdy.8" "PAM_HOWDY(8)\n")
  if(tool)
    if(tool STREQUAL "groff")
      string(CONCAT check
             "test \"$#\" -eq 4 && test \"$1\" = -man && test \"$2\" = -Tutf8"
             " && test \"$3\" = -P-cbou || exit 2\n"
             "read -r title < \"$4\"")
    elseif(tool STREQUAL "mandoc")
      string(CONCAT check
             "test \"$#\" -eq 3 && test \"$1\" = -T && test \"$2\" = utf8 || exit 2\n"
             "read -r title < \"$3\"")
    else()
      message(FATAL_ERROR "Unknown renderer tool: ${tool}")
    endif()
    file(WRITE "${dir}/${tool}" "#!/bin/sh\n${check} || exit 1\n${script}\n")
    file(CHMOD "${dir}/${tool}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
  endif()
  add_test(NAME ${name} COMMAND "${DOCS_TEST}" --render
           "${dir}/howdy.1" "${dir}/howdy.ini.5" "${dir}/pam_howdy.8")
  set_tests_properties(${name} PROPERTIES ENVIRONMENT "PATH=${dir}" SKIP_RETURN_CODE 77)
endfunction()

renderer_case(render-pass groff "echo warning >&2\necho \"$title\"")
renderer_case(render-missing "" "")
renderer_case(render-stderr mandoc [[echo "$title" >&2]])
renderer_case(render-wrong-page groff [[echo 'HOWDY(1)']])
renderer_case(render-empty-last mandoc [[test "$title" = 'PAM_HOWDY(8)' || echo "$title"]])
renderer_case(render-77 mandoc "echo \"$title\"\nexit 77")
renderer_case(render-127 groff "echo \"$title\"\nexit 127")
