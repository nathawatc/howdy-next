# Check Another Compiler or Target

## Select a Native Build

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
ctest --preset "$preset" --test-dir "$dir"
```

## Cross-Compile

Supply a toolchain file and target dependencies, including OpenCV, PAM, and libcurl.
Set `CMAKE_SYSROOT`, `CMAKE_FIND_ROOT_PATH`, or a target-only `PKG_CONFIG_LIBDIR` to isolate
pkg-config metadata. Check inherited `PKG_CONFIG_SYSROOT_DIR` and `PKG_CONFIG_LIBDIR` values
because they override the defaults.

The build runs `howdy_config_generator` and `howdy_docs_generator` for the target. Staged install
preflight also runs target code. Set `toolchain` to the absolute toolchain file path and provide
`CMAKE_CROSSCOMPILING_EMULATOR`. For example, for AArch64:

```sh
cmake -S . -B build/cross -DCMAKE_TOOLCHAIN_FILE="${toolchain:?Set the toolchain file}" \
  -DCMAKE_CROSSCOMPILING_EMULATOR='/usr/bin/qemu-aarch64;-L;/usr/aarch64-linux-gnu'
cmake --build build/cross --parallel "$(nproc)"
```

Use a quoted semicolon-separated list for emulator arguments. If the emulator needs no arguments,
pass its executable path alone.
