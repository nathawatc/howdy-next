#!/usr/bin/env bash
set -euo pipefail

# INV-TEST-002: CTest can return success with skipped or disabled cases.
check_report() {
	local result
	result=$(xmllint --nonet --xpath "$(< ci/check_ctest.xpath)" "${!#}") || return "$?"
	if [[ $# == 1 && $result == true:* ]] || [[ $# == 2 && $1 == --pinned && $result == true:true ]]; then
		return 0
	fi
	echo "Invalid or incomplete CTest report: $* (complete:pinned=$result)" >&2
	return 1
}

if [[ $1 == check ]]; then
	shift
	check_report "$@"
	exit
fi

selection=() evidence=(--pinned)
if [[ $1 == image ]]; then
	CC=clang CXX=clang++ cmake --preset debug -DHOWDY_WARNINGS_AS_ERRORS=ON
	cmake --build --preset debug --target howdy_download_models_test howdy_face_model_test --parallel 4
	preset=debug build=build/debug report=$PWD/build/debug/image.xml
	selection=(-R '^native-face-model-pinned$')
else
	preset=$1 build=$2 report=$3
fi

if [[ $preset == fuzz ]]; then
	selection=(-R 'fuzz-replay$')
	evidence=()
else
	"$build/src/cli/tests/howdy_download_models_test" --verify-fixtures "${HOWDY_FACE_MODEL_FIXTURE_DIR:?Missing offline fixtures}"
fi
rm -f -- "$report"
ctest --preset "$preset" --test-dir "$build" "${selection[@]}" --output-junit "$report"
check_report "${evidence[@]}" "$report"
