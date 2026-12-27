# Optional Compiler and Sanitizer Builds

Select only the configuration relevant to the change, not the full CI matrix:

- Portability or shared headers: `debug` with the other compiler (`gcc`/`g++` or `clang`/`clang++`).
- Optimization or hardening: `release` with the affected compiler.
- Memory, lifetime, or undefined behavior: `asan` with Clang. The test preset supplies ASan + UBSan
  options and label exclusions.

CMake remembers the compiler on first configure. Set `cc`, `cxx`, and `preset` for the selected
check and use the same isolated directory for configure, build, and test. For example:

```sh
cc=clang cxx=clang++ preset=asan
dir="build/$cc-$preset"
CC="$cc" CXX="$cxx" cmake --preset "$preset" -B "$dir" -DHOWDY_WARNINGS_AS_ERRORS=ON
cmake --build "$dir" --parallel "$(nproc)"
ctest --preset "$preset" --test-dir "$dir" --no-tests=error
```
