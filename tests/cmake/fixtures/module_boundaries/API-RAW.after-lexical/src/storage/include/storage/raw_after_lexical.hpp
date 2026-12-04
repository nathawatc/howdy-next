#pragma once
/*
 * void FakeComment(int descriptor);
 */
inline constexpr auto kRaw = R"raw(
void FakeRaw(int channel);
)raw";
inline constexpr auto kStr = "void FakeStr(int socket);";
// Genuine raw descriptor parameter must be reported at line 10:
void                  RealViolation(int descriptor);
