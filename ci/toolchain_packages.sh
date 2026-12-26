#!/usr/bin/env bash
set -euo pipefail

case "$1" in
	arch)
		# Package order is part of the ccache fingerprint.
		pacman -Q cmake ccache clang gcc glibc opencv pam yyjson libinih curl openssl libevdev
		;;
	*)
		echo "Unsupported CI distribution: $1" >&2
		exit 1
		;;
esac
