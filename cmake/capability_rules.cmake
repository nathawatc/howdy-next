# Text checks complement clang-tidy's AST checks and include public headers with no own TU.
string(CONCAT os_header_regex
    "#[ \t]*include[ \t]*[<\"](unistd[.]h|fcntl[.]h|sys/[^>\"]+|"
    "linux/[^>\"]+|asm/[^>\"]+|security/[^>\"]+|"
    "(pwd|grp|signal|spawn|poll|termios|syslog|dirent|sched|dlfcn)[.]h)[>\"]")
string(CONCAT capability_api_regex "^src/(storage_readiness|storage|model_assets|vision|"
                                   "compare[^/]*|config_file|config|runtime_descriptors)/include/")
string(CONCAT raw_parameter_regex
    "[(,][ \t\r\n]*((const[ \t\r\n]+)?int[ \t\r\n]+[A-Za-z0-9_]*fd[A-Za-z0-9_]*|"
    "(const[ \t\r\n]+)?std::filesystem::path([ \t\r\n]+const)?[ \t\r\n]*"
    "(&&?)?[ \t\r\n]*[A-Za-z_][A-Za-z0-9_]*)")

function(howdy_os_header_fix header output)
  if(header MATCHES "pwd|grp")
    set(owner "support/passwd_lookup.hpp or support/privilege_drop.hpp")
  elseif(header MATCHES "wait|spawn|signal")
    set(owner "support/child_process.hpp")
  elseif(header MATCHES "syslog")
    set(owner "support/system_log.hpp")
  elseif(header MATCHES "socket")
    set(owner "protocol/helper_channel.hpp")
  elseif(header MATCHES "sys/file")
    set(owner "support/secure_open.hpp (AcquireValidatedLock)")
  else()
    set(owner "support/secure_open.hpp or support/fd_io.hpp")
  endif()
  set(${output} "call the owning interface in ${owner}" PARENT_SCOPE)
endfunction()

function(howdy_check_capability_rules path text)
  set(os_boundary_root "^src/(support|protocol|pam|compare_privileges|compare_sandbox)/")
  if(NOT (path MATCHES "${os_boundary_root}" OR path MATCHES "^bin/pam_howdy/"))
    howdy_scan_lines("${text}" "${os_header_regex}" headers)
    foreach(hit IN LISTS headers)
      if(NOT hit MATCHES "^[0-9]+:[ \t]*${os_header_regex}")
        continue()
      endif()
      set(header "${CMAKE_MATCH_1}")
      if(header STREQUAL "sys/types.h")
        continue()
      endif()
      string(REGEX REPLACE "^([0-9]+):.*$" "\\1" line_number "${hit}")
      howdy_os_header_fix("${header}" fix)
      docs_for(INV-MOD-005 docs)
      howdy_scan_report(
        findings OS-HEADER "${path}:${line_number}" "raw OS header '${header}'"
        "INV-MOD-005: direct operating system calls belong at the OS boundary" "${fix}" "${docs}")
    endforeach()
  endif()

  if(path MATCHES "${capability_api_regex}")
    # Public declarations can wrap the type and parameter name across several lines.
    string(REGEX REPLACE "//[^\n]*" "" declarations "${text}")
    string(REGEX MATCHALL "${raw_parameter_regex}" parameters "${declarations}")
    foreach(parameter IN LISTS parameters)
      if(parameter MATCHES "std::filesystem::path.*[ \t\r\n&]display_[A-Za-z0-9_]+$")
        continue()
      endif()
      string(FIND "${declarations}" "${parameter}" offset)
      string(SUBSTRING "${declarations}" 0 ${offset} before)
      string(REGEX REPLACE "[^\n]" "" lines "${before}")
      string(LENGTH "${lines}" line_number)
      math(EXPR line_number "${line_number} + 1")
      string(REGEX REPLACE "[ \t\r\n]+" " " spelling "${parameter}")
      docs_for(INV-MOD-006 docs)
      howdy_scan_report(
        findings API-RAW "${path}:${line_number}" "unvalidated security parameter '${spelling}'"
        "INV-MOD-006: public security inputs carry the capability established by their owner"
        "take the capability and construct it with its factory in docs/INVARIANTS.md#capabilities"
        "${docs}")
    endforeach()
  endif()
  set(findings "${findings}" PARENT_SCOPE)
endfunction()
