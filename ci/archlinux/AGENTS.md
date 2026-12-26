# Arch Linux CI Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Related: [ARM base](../archlinuxarm/AGENTS.md).

## Image Trust

- Use `docker.io/library/archlinux:latest` on x86_64. Both Arch bases roll. Review upstream
  keyring initialization and the actual layers of each candidate before release. A clean final
  filesystem cannot rule out private material deleted in a later layer. Never log key contents.
- Bind-mount [provision.sh](../internal/provision.sh) in both Containerfiles. Preserve inherited
  public trust: enforce global and effective repository signature policies before the full upgrade,
  and reject signing material before committing that layer. Never reset the keyring or relax trust.

## Packages

- Use pacman binaries, including OpenCV, and clear package caches in the provisioning layer.
  Match project and `.clang-tidy` version floors. Retain Qt for preview, Thai locale sources for
  PAM translations and Dutch for decimal parsing and writes.
- Keep [toolchain package ordering](../internal/toolchain_packages.sh) stable for cache compatibility.
