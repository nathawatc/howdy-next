#!/usr/bin/env bash
set -euo pipefail

# Only the initial setup needs root. Never recursively chown a build tree.
if ((EUID == 0)); then
	uid=$(id -u nobody)
	gid=$(id -g nobody)
	((uid != 0 && gid != 0)) || exit 1
	export HOME=${HOWDY_CI_HOME:-/tmp/ci-home}
	if [[ $1 == --prepare ]]; then
		install -d -m 0700 -o "$uid" -g "$gid" "$HOME"
		install -d -m 0755 -o "$uid" -g "$gid" build "${CCACHE_DIR:?}" "${HOWDY_CI_ARTIFACTS:?}"
		chown -R "$uid:$gid" "$CCACHE_DIR"
	fi
	exec setpriv --reuid="$uid" --regid="$gid" --init-groups bash ci/run.sh "$@"
fi

export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=safe.directory GIT_CONFIG_VALUE_0="$PWD"
if [[ $1 == --prepare ]]; then
	mkdir -p build "${CCACHE_DIR:?}" "${HOWDY_CI_ARTIFACTS:?}"
	toolchain() {
		id
		for tool in gcc clang cmake ctest ccache pkg-config; do "$tool" --version; done
	}
	set -- --log toolchain.txt toolchain
fi
if [[ $1 == --log ]]; then
	log=${HOWDY_CI_ARTIFACTS:?}/${2:?}
	# Only a fresh file directly inside the artifact directory or one fuzzer subdirectory.
	[[ $# -ge 3 && $2 =~ ^[a-zA-Z0-9_-]+(/[a-zA-Z0-9_-]+)?\.(txt|log)$ && ! -L ${log%/*} && ! -e $log && ! -L $log ]] || exit 1
	shift 2
	set -C
	exec 3> "$log"
	"$@" 3>&- 2>&1 | tee /dev/fd/3
	exit
fi
exec "$@"
