# Howdy Next

Modern C++ reimplementation of Howdy facial authentication on Linux

[Arch Linux (AUR)](https://github.com/nathawatc/howdy-next/wiki#installation) ·
[NixOS](https://github.com/nathawatc/howdy-next/wiki/NixOS) ·
[Quickstart](https://github.com/nathawatc/howdy-next/wiki#quickstart) ·
[Troubleshooting](https://github.com/nathawatc/howdy-next/wiki/Troubleshooting)

> [!WARNING]
> A photo or a screen can fool a standard RGB webcam. Use an IR camera when
> possible and keep password authentication available as a fallback.

## Build from Source

Dependencies:

| Component | Requirements |
| --- | --- |
| System | Linux 5.3+, glibc 2.36+, PAM, libevdev |
| Toolchain | GCC or Clang with C++23, CMake 3.31+, GNU Make or Ninja, pkgconf |
| Vision | OpenCV 5.0.0+ with HighGUI |
| Configuration | libinih 59+, yyjson 0.12.0+ |
| Downloads | libcurl 7.85.0+, OpenSSL |
| Translations | gettext |

### Kernel, OpenCV and Gettext Requirements

- The PAM comparison process needs `pidfd_open`, `eventfd`, and `ppoll`. CMake
  does not check for these kernel interfaces.
- The graphical preview uses OpenCV HighGUI. Your distribution's OpenCV package
  may pull in Qt as its GUI backend. Howdy does not require Qt directly.
- With `BUILD_TESTING=OFF`, the only gettext tool needed is `msgfmt`.
  Translation tests also need `xgettext`, `msgcmp`, and `msgattrib`.
  The `howdy-pot` target needs `xgettext`, and `howdy-update-po` also needs `msgmerge`.

### Debug

```sh
cmake --preset debug
cmake --build --preset debug \
  --parallel "$(nproc)"
ctest --preset debug
```

Run tests as a normal user. CTest reports unavailable checks as skipped; rerun with `-V` for
reasons. Full coverage needs Git, `mandoc` or `groff`, Dutch and Thai UTF-8 locales, and
[verified local ONNX models](.agents/skills/verify-changes/references/model-inference.md).
The [privileged suite](.agents/skills/verify-changes/references/privileged-e2e.md) is opt-in.

With Nix, use `nix develop` for a development shell or `nix build` for the package.

### Release

Choose your install prefix at configure time. This example uses `/usr`.
**Do not mix source installs with AUR packages.**

```sh
cmake --preset release \
  -DCMAKE_INSTALL_PREFIX=/usr
cmake --build --preset release \
  --parallel "$(nproc)"
ctest --preset release
```

Install after the tests pass.

```sh
sudo cmake --install build/release
```

A fresh install creates an empty model directory. Follow the
[Quickstart](https://github.com/nathawatc/howdy-next/wiki#quickstart) to download
YuNet and SFace before enrolling your face.

#### Packaging and Install Paths

- To change the prefix, reconfigure with `-DCMAKE_INSTALL_PREFIX=<path>`.
  Howdy does not support `cmake --install --prefix`.
- Use an absolute `DESTDIR` for staged installs. Howdy rejects unsafe symlinks,
  hard links, special files, and non-copy `CMAKE_INSTALL_MODE` values.
  Installation preserves existing `config.ini` files.
- See [CMake Flags](https://github.com/nathawatc/howdy-next/wiki/CMake-Flags)
  for the `HOWDY_*` options and their defaults.

## Offline Reference

| Command | Contents |
| --- | --- |
| `man 1 howdy` | CLI commands and options |
| `man 5 howdy.ini` | Configuration, defaults and valid ranges |
| `man 8 pam_howdy` | PAM configuration and workaround modes |
| `journalctl -b -t pam_howdy` | PAM diagnostics for the current boot |

## Contributing

Howdy Next is feature-complete and actively maintained. We focus on bug fixes,
security, and compatibility. See the [contribution guide](CONTRIBUTING.md).

## License

[GPL-3.0-or-later](LICENSE). Revisions before the GPL relicensing commit remain
under the MIT License. See [third-party notices](THIRD_PARTY_NOTICES.md) for
the licenses of bundled materials.
