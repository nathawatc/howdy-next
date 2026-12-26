#!/usr/bin/env bash
set -Eeuo pipefail

[[ $(uname -m) == "$ARCHITECTURE" ]]
export CCACHE_DIR=${CCACHE_DIR:-/tmp/ccache} CCACHE_COMPRESS=1
home=/tmp/ci-home
caches=("$CCACHE_DIR")
build_args=()
test_args=()
models=()
if [[ $1 == fuzz ]]; then
	id=fuzz preset=fuzz cc=clang cxx=clang++
	export CCACHE_MAXSIZE=100M
	fuzzers=(howdy_runtime_descriptor_message_fuzzer howdy_config_key_file_fuzzer)
	build_args=(--target "${fuzzers[@]}" "${fuzzers[@]/%_fuzzer/_fuzz_replay}")
	test_args=(-R 'fuzz-replay$')
else
	id=$1 preset=$2 cc=$3 cxx=$4
	export CCACHE_MAXSIZE=200M
	case "$5" in
		download) models=(--download-fixtures) ;;
		verify) models=(--verify-fixtures) ;;
		pinned) models=(--download-fixtures --verify-fixtures) ;;
		offline) unset HOWDY_FACE_MODEL_FIXTURE_DIR ;;
		*)
			echo 'Invalid model verification mode' >&2
			exit 1
			;;
	esac
	if ((${#models[@]})); then
		export HOWDY_FACE_MODEL_FIXTURE_DIR=${HOWDY_FACE_MODEL_FIXTURE_DIR:-/tmp/howdy-face-models}
		caches+=("$HOWDY_FACE_MODEL_FIXTURE_DIR")
	fi
fi

logs=${HOWDY_CI_ARTIFACTS:-/tmp/ci-artifacts}/$id
uid=$(id -u nobody)
gid=$(id -g nobody)
install -d -m 0755 -o "$uid" -g "$gid" build "${caches[@]}" "$logs"
install -d -m 0700 -o "$uid" -g "$gid" "$home"
chown -R "$uid:$gid" "${caches[@]}"
git config --system --add safe.directory "$PWD"

as_user() {
	setpriv --reuid="$uid" --regid="$gid" --init-groups env HOME="$home" "$@"
}
test "$(as_user id -u)" -ne 0
trap 'as_user ccache --show-stats 2>&1 | tee "$logs/ccache.txt"' EXIT

if [[ $preset != fuzz ]]; then
	{
		printf 'effective test identity: '
		as_user id
		for tool in gcc clang cmake ctest ccache pkg-config; do
			"$tool" --version
		done
		bash ci/internal/toolchain_packages.sh "$DISTRIBUTION"
	} 2>&1 | tee "$logs/toolchain.txt"
fi

as_user env CC="$cc" CXX="$cxx" cmake --preset "$preset" -DHOWDY_WARNINGS_AS_ERRORS=ON \
	2>&1 | tee "$logs/configure.log"
as_user cmake --build --preset "$preset" "${build_args[@]}" --parallel "$(nproc)" \
	2>&1 | tee "$logs/build.log"
for mode in "${models[@]}"; do
	as_user "build/$preset/src/cli/tests/howdy_download_models_test" "$mode" "$HOWDY_FACE_MODEL_FIXTURE_DIR"
done
as_user ctest --preset "$preset" --no-tests=error "${test_args[@]}" --output-junit "$logs/ctest.xml" \
	2>&1 | tee "$logs/ctest.log"
as_user python3 ci/internal/check_tests.py "$logs/ctest.xml"

if [[ $preset == fuzz ]]; then
	for target in "${fuzzers[@]}"; do
		corpus="$PWD/build/fuzz/corpus/$target"
		artifact="$logs/$target"
		as_user mkdir -p "$corpus" "$artifact"
		as_user env ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
			timeout --foreground --kill-after=5s 75s "$PWD/build/fuzz/fuzzers/$target" \
			-max_total_time=60 -artifact_prefix="$artifact/" "$corpus" 2>&1 | tee "$artifact/run.log"
	done
fi
