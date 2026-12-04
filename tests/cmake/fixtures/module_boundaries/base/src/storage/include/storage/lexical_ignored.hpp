#pragma once
/*
 * Block comment with a fake raw descriptor signature:
 * void IgnoredInComment(int descriptor);
 */
inline constexpr auto kDoc = "void IgnoredInString(int channel);";
inline constexpr auto kRaw = R"doc(
void IgnoredInRawString(int socket);
)doc";
void                  AllowedAfterLexical(int error_code);
