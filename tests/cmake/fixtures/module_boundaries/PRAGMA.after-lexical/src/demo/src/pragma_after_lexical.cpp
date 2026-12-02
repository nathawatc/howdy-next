/*
 * Fake pragma inside block comment:
 * #pragma GCC diagnostic ignored "-Wall"
 */
const char *kRaw = R"raw(
#pragma GCC diagnostic ignored "-Wall"
)raw";
const char *kStr = "#pragma GCC diagnostic ignored \"-Wall\"";
// Genuine pragma must be reported at line 10:
#pragma GCC diagnostic ignored "-Wall"
