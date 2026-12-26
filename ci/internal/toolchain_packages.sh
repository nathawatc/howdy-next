#!/usr/bin/env bash
set -euo pipefail

case "$1" in
	arch)
		# Package order is part of the ccache fingerprint.
		packages=$(pacman -Q cmake ccache clang gcc glibc opencv pam yyjson libinih curl openssl libevdev)
		;;
	*)
		echo "Unsupported CI distribution: $1" >&2
		exit 1
		;;
esac

if [[ ${2-} == --fingerprint ]]; then
	hash=$(sha256sum <<< "$packages")
	echo "toolchain_hash=${hash:0:16}"
else
	printf '%s\n' "$packages"
fi
