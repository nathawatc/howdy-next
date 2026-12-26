# Arch Linux ARM CI Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Related: [shared Arch contracts](../archlinux/AGENTS.md).

- Use [lfdevs/archlinuxarm:base-devel](https://github.com/lfdevs/archlinuxarm-docker) on native
  AArch64. Match the resolved `linux/arm64` layers to upstream rootfs exclusions, not a later
  lookup of the tag. The CLI checks layer hashes and keyring paths, not publisher identity.
- Match the keyring to the [official signing key](https://archlinuxarm.org/about/package-signing)
  (`68B3537F39A313B3E574D06777193F152BDBE6A6`) and verify signed ARM packages with it.
- Confirm the ARM repositories supply compatible OpenCV modules and Clang sanitizer runtimes.
  Report missing packages or version gaps rather than weakening the shared build.
