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
    # Public declarations can wrap the type and parameter name across several lines.
    string(REGEX REPLACE "//[^\n]*" "" declarations "${text}")
    string(REGEX REPLACE "/\\*[^*]*\\*/" "" declarations "${declarations}")
    string(REGEX MATCHALL "${raw_parameter_regex}" parameters "${declarations}")
    foreach(parameter IN LISTS parameters)
      if(parameter MATCHES "std::filesystem::path.*[ \t\r\n&]display_[A-Za-z0-9_]+$")
        continue()
      endif()
      if(parameter MATCHES "${allowed_int_parameter_regex}")
        continue()
      endif()
      string(FIND "${declarations}" "${parameter}" offset)
      string(REGEX MATCH "^[(,][ \t\r\n]*" leading_ws "${parameter}")
      string(LENGTH "${leading_ws}" leading_len)
      math(EXPR param_offset "${offset} + ${leading_len}")
      string(SUBSTRING "${declarations}" 0 ${param_offset} before)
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
