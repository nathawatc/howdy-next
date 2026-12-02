/* Leading block comment before a legitimate include */ #include "private_detail.hpp"
/*
 * Multiline block comment with embedded * and fake directives:
 * #include "other/api.hpp"
 * #include "../secret.hpp"
 * #pragma GCC diagnostic ignored "-Wall"
 */
const char *kEscaped = "fake \"#include \\\"other/api.hpp\\\"\" and \"#pragma GCC diagnostic ignored\"";
const char  kQuote   = '"';
const char *kRaw     = R"raw(
#include "other/api.hpp"
#include "../secret.hpp"
#pragma GCC diagnostic ignored "-Wall"
)raw";
// Spliced single-line comment must ignore the next physical line: \
#include "other/api.hpp"
#include \
"bridge/api.hpp"
int         LexicalIgnoredOk();
