# Howdy Next

Howdy Next brings facial authentication to Linux through PAM.

[Arch Linux (AUR)](https://github.com/nathawatc/howdy-next/wiki#installation) ·
[NixOS](https://github.com/nathawatc/howdy-next/wiki/NixOS) ·
[Quickstart](https://github.com/nathawatc/howdy-next/wiki#quickstart) ·
[Troubleshooting](https://github.com/nathawatc/howdy-next/wiki/Troubleshooting)

> [!WARNING]
> A photo or screen can fool an RGB webcam. Howdy does not check for liveness,
> even with an infrared camera. Keep password authentication available.

## Install from Source

Do not mix a source install with an AUR package.

| Component | Requirements |
| --- | --- |
| System | Linux 5.3+, glibc 2.36+, PAM, libevdev |
| Toolchain | GCC or Clang with C++23, CMake 3.31+, GNU Make or Ninja, pkgconf |
| Vision | OpenCV 5.0.0+ with HighGUI |
| Configuration | libinih 59+, yyjson 0.12.0+ |
| Downloads | libcurl 7.85.0+, OpenSSL |
| Translations | gettext |

### Check Dependencies

- The PAM comparison process needs `pidfd_open`, `eventfd`, and `ppoll`. CMake
  does not check for these kernel interfaces.
- The graphical preview uses OpenCV HighGUI. Your distribution's OpenCV package
  may pull in Qt as its GUI backend. Howdy does not require Qt directly.
- Translations require `msgfmt`. Tests also need `xgettext`, `msgcmp`, and `msgattrib`.

### Build and Install

Choose the install prefix when you configure CMake. Howdy does not support
`cmake --install --prefix`. See [CMake flags](https://github.com/nathawatc/howdy-next/wiki/CMake-Flags)
for other options.

Build and test as a normal user:

```sh
cmake --preset release \
  -DCMAKE_INSTALL_PREFIX=/usr
cmake --build --preset release --parallel "$(nproc)"
ctest --preset release
```

Install only from a trusted build tree after the tests pass. The default install
sets the setuid bit on `howdy-auth-helper`.

```sh
sudo cmake --install build/release
```

For a staged install, use an absolute `DESTDIR` that untrusted users cannot modify.
Leave `CMAKE_INSTALL_MODE` unset or use `COPY`. CMake keeps an existing regular
`config.ini` with a single link at the destination. It rejects symlinks in the
config path, hard-linked configs, and special files. It does not repair permissions.

## Set up Authentication

Follow the [quickstart](https://github.com/nathawatc/howdy-next/wiki#quickstart) to download
YuNet and SFace and enroll your face. Run `sudo howdy test` before editing PAM.
Keep a root shell open until you verify password fallback in a separate session.
See [PAM integration](https://github.com/nathawatc/howdy-next/wiki/PAM-Integration)
for service ordering and lock screens.

## Offline Reference

| Command | Contents |
| --- | --- |
| `man 1 howdy` | CLI commands and options |
| `man 5 howdy.ini` | Configuration, defaults and valid ranges |
| `man 8 pam_howdy` | `pam_howdy(8)` module options and service examples |

To find Howdy messages from the current boot, run `sudo journalctl -b -g howdy`.
PAM messages can appear under the calling service's name.

## Contributing

Howdy Next is feature-complete and actively maintained. We focus on bug fixes,
security, and compatibility. See the [contribution guide](CONTRIBUTING.md).

## License

[GPL-3.0-or-later](LICENSE). Revisions before the GPL relicensing commit remain
under the MIT License. See [third-party notices](THIRD_PARTY_NOTICES.md) for
the licenses of bundled materials.
