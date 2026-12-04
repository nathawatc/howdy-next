# Check public capability signatures, including headers outside the compile database.
string(CONCAT capability_api_regex "^src/(storage_readiness|storage|model_assets|vision|"
                                   "compare[^/]*|config_file|config|runtime_descriptors)/include/")
# Match raw `int` and `std::filesystem::path` parameters (named or unnamed, optional const /
# pointer / reference) in public capability headers regardless of parameter naming.
string(CONCAT raw_param_tail "(([ \t\r\n]*[*&])+[ \t\r\n]*([A-Za-z_][A-Za-z0-9_]*|[,)=])|"
                             "[ \t\r\n]+[A-Za-z_][A-Za-z0-9_]*|[ \t\r\n]*[,)=])")
string(
  CONCAT
    raw_parameter_regex
    "[(,][ \t\r\n]*("
    "(const[ \t\r\n]+)?int([ \t\r\n]+const)?${raw_param_tail}|"
    "(const[ \t\r\n]+)?std::filesystem::path([ \t\r\n]+const)?${raw_param_tail})")
# Narrow allowlist of non-descriptor domain integers in public capability headers.
string(
  CONCAT
    allowed_int_parameter_regex
    "^[(,][ \t\r\n]*(const[ \t\r\n]+)?int([ \t\r\n]+const)?[ \t\r\n]+"
    "(argc|error_code|error_number|exposure|property|frame_number|channels)$")

function(howdy_check_capability_rules path text)
  if(path MATCHES "${capability_api_regex}")
    # `text` is already line-preservingly stripped of comments and literals by
    # howdy_scan_strip_cpp_lexical(); public declarations can wrap across lines.
    string(REGEX MATCHALL "${raw_parameter_regex}" parameters "${text}")
    set(search_offset 0)
    foreach(parameter IN LISTS parameters)
      string(SUBSTRING "${text}" ${search_offset} -1 remaining)
      string(FIND "${remaining}" "${parameter}" rel_offset)
      string(LENGTH "${parameter}" param_len)
      if(rel_offset EQUAL -1)
        set(offset 0)
      else()
        math(EXPR offset "${search_offset} + ${rel_offset}")
        math(EXPR search_offset "${offset} + ${param_len}")
      endif()
      if(parameter MATCHES "std::filesystem::path.*[ \t\r\n&]display_[A-Za-z0-9_]+$")
        continue()
      endif()
      if(parameter MATCHES "${allowed_int_parameter_regex}")
        continue()
      endif()
      string(REGEX MATCH "^[(,][ \t\r\n]*" leading_ws "${parameter}")
      string(LENGTH "${leading_ws}" leading_len)
      math(EXPR param_offset "${offset} + ${leading_len}")
      string(SUBSTRING "${text}" 0 ${param_offset} before)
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
