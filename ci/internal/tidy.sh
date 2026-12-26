#!/usr/bin/env bash
set -Eeuo pipefail

git config --system --add safe.directory "$PWD"
logs=${HOWDY_CI_ARTIFACTS:-/tmp/ci-artifacts}/tidy
mkdir -p "$logs"
head=$(git rev-parse HEAD)
case ${GITHUB_EVENT_NAME:-local} in
	pull_request)
		# The synthetic merge commit's first parent is the exact base being merged onto.
		base=$(git rev-parse --verify --quiet HEAD^1) || base=$PR_BASE_SHA
		;;
	push) base=$PUSH_BEFORE_SHA ;;
	workflow_dispatch | local)
		base=${1-}
		if [[ -z $base ]]; then
			if ! base=$(git merge-base HEAD origin/main 2> /dev/null) || [[ $base == "$head" ]]; then
				base=HEAD~1
			fi
		fi
		;;
	*)
		echo "Unsupported event: $GITHUB_EVENT_NAME" >&2
		exit 1
		;;
esac
if [[ -z $base || $base =~ ^0+$ ]]; then
	echo 'Missing or all-zero comparison base' >&2
	exit 1
fi
base=$(git rev-parse --verify --end-of-options "$base^{commit}")
if [[ $base == "$head" && -n ${GITHUB_EVENT_NAME-} ]]; then
	echo "Comparison base equals HEAD ($head); refusing empty diff" >&2
	exit 1
fi
printf 'clang-tidy comparison base: %s\n' "$base"
cmake --preset debug 2>&1 | tee "$logs/configure.log"
cmake --build --preset debug --target howdy_version_metadata 2>&1 | tee "$logs/generate-headers.log"
cmake -DBUILD_DIR=build/debug -DBASE="$base" -P cmake/tidy_incremental.cmake \
	2>&1 | tee "$logs/clang-tidy.log"
