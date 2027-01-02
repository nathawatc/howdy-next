# Howdy Next

Small and simple face authentication for Linux.

[Arch Linux (AUR)](https://github.com/nathawatc/howdy-next/wiki#installation) ·
[NixOS](https://github.com/nathawatc/howdy-next/wiki/NixOS) ·
[Quickstart](https://github.com/nathawatc/howdy-next/wiki#quickstart) ·
[Troubleshooting](https://github.com/nathawatc/howdy-next/wiki/Troubleshooting)

> [!WARNING]
> A photo or a screen can fool an RGB webcam. Use an infrared (IR) camera when
> possible: screens do not reproduce IR light, and printed photos often look
> wrong in it. This makes fooling Howdy harder, not impossible, because it does
> not check for liveness. Keep password authentication available.

## Install from Source

Do not mix a source install with an AUR package.

| Component | Requirements |
| --- | --- |
| System | Linux 6.9+, glibc 2.40+, x86_64 or aarch64 |
| Toolchain | Rust 1.95+, a C compiler, pkgconf |
| Libraries | Linux-PAM, libseccomp, Wayland client |
| Preview window | libxkbcommon, and on X11 also libX11, libXcursor, and libXi |
| Models | curl, to download [YuNet and MobileFaceNet](THIRD_PARTY_NOTICES.md), about 4 MB |
| Translations | gettext |

riscv64 builds, but nobody has tested it.

### Check Dependencies

- Cargo downloads the Rust crates. Install everything else with your package manager.
- The build does not check the kernel version or the preview window libraries. The preview loads
  those libraries when it opens. To diagnose without a window, use `howdy-next test --headless`.
- The build downloads both models to `target/models` once and checks them. To build offline, download
  them yourself, keep their names, and add `--models /path/to/models` to the `dist` command.

### Build and Install

Choose the install paths when you build, because the programs contain them. The default prefix is
`/usr/local`, where PAM does not look for modules. To use the directories of your distribution, add
its paths to the `dist` command:

| Distribution | Paths |
| --- | --- |
| Arch Linux | `prefix=/usr libexecdir=lib` |
| Fedora | `prefix=/usr libdir=lib64` |
| Debian, Ubuntu | `prefix=/usr libdir=lib/$(gcc -print-multiarch)` |

[build.rs](crates/files/build.rs) lists the other paths and the defaults.

Build and test as a normal user. For example, on Arch Linux:

```sh
cargo xtask dist prefix=/usr libexecdir=lib
cargo test --workspace --locked
```

Install only from a trusted build tree after the tests pass. The default install sets the setuid bit
on `howdy-next-auth-helper`.

```sh
sudo target/dist/xtask install
```

The installer keeps an existing `config.toml` and your enrollments. It never edits PAM services.
It also adds a [systemd drop-in](crates/xtask/10-howdy-next.conf) that lets polkit's authentication
helper use cameras and `/dev/uinput`. Run `sudo systemctl daemon-reload` to apply it.

For a staged install, set `DESTDIR` to an absolute path that untrusted users cannot modify. To
cross-compile, use `dist --target`. To leave privileges to a wrapper, set its path with `authhelper`
and use `install --no-setuid`.

### Uninstall

Remove the module from your PAM services first. Then run the command below. It keeps the
configuration and enrollments. Uninstall before you build with different paths.

```sh
sudo target/dist/xtask uninstall
```

## Set up Authentication

Follow the [quickstart](https://github.com/nathawatc/howdy-next/wiki#quickstart), or:

1. Set `video.device_path` in `/etc/howdy-next/config.toml` to your camera.
2. Run `sudo howdy-next add`. Repeat it for several head positions, because a face that looks up or
   to the side can score too low against a single enrollment.
3. Run `sudo howdy-next test` before you edit PAM. It shows live scores. If your camera scores low,
   adjust `face.match_threshold`.
4. Add the module to a PAM service. `man 8 pam_howdy_next` has examples.

Keep a root shell open until you verify password fallback in a separate session.
See [PAM integration](https://github.com/nathawatc/howdy-next/wiki/PAM-Integration)
for service ordering and lock screens.

## Offline Reference

| Command | Contents |
| --- | --- |
| `man 1 howdy-next` | CLI commands and options |
| `man 5 howdy-next.toml` | Configuration, defaults and valid ranges |
| `man 8 pam_howdy_next` | Module options and PAM service examples |

To find Howdy messages from the current boot, run `sudo journalctl -b -g howdy`.
PAM messages can appear under the calling service's name.

## Contributing

Howdy Next is feature-complete and actively maintained. We focus on bug fixes,
security, and compatibility. See the [contribution guide](CONTRIBUTING.md).

## License

[GPL-3.0-or-later](LICENSE). Revisions before the GPL relicensing commit remain
under the MIT License. See [third-party notices](THIRD_PARTY_NOTICES.md) for
the licenses of bundled materials.
