#!/usr/bin/env bash
set -euo pipefail
if ! command -v xmllint > /dev/null; then
	echo "SKIP: xmllint unavailable"; exit 77
fi

checker=("$@")
report=$(mktemp)
trap 'rm -f "$report"' EXIT

check() {
	local expected=$1 text=$2 result=0
	shift 2
	printf '%s\n' "$text" > "$report"
	"${checker[@]}" "$@" "$report" > /dev/null 2>&1 || result=$?

	if [[ $result != "$expected" ]]; then
		printf 'Expected %s, got %s for %s: %s\n' "$expected" "$result" "$*" "$text" >&2
		exit 1
	fi
}

summary='tests="1" skipped="0" failures="0" disabled="0"'
marker='Pinned ONNX inference passed'
valid="<testsuite $summary><testcase name=\"native-face-model-pinned\" status=\"run\"><system-out>before
$marker
after</system-out></testcase></testsuite>"
check 0 "$valid" --pinned
check 0 "${valid/$marker/}"
check 0 "${valid/$summary/$summary errors=\"0\"}" --pinned
# xmllint reports a malformed document with exit code 4.
check 4 ''
check 4 '<testsuite>'
check 1 "${valid//testsuite/results}"
check 1 "<testsuite ${summary/1/0}/>"
check 1 "${valid/1/2}"
check 1 "${valid/1/NaN}"
check 1 "${valid/$summary/$summary errors=\"1\"}"
for field in skipped disabled failures; do
	check 1 "${valid/$field=\"0\"/}"
	check 1 "${valid/$field=\"0\"/$field=\"1\"}"
done
check 1 "${valid/status=\"run\"/}"
check 1 "${valid/run/notrun}"
for child in skipped failure error; do
	check 1 "${valid/<system-out>/<${child}\/><system-out>}"
done
check 1 "${valid/$marker/}" --pinned
check 1 "${valid/$marker/not $marker}" --pinned
check 1 "${valid/$marker/$marker suffix}" --pinned
check 1 "${valid/$marker/<fake>$marker<\/fake>}" --pinned
check 1 "${valid/$marker/Pinned <fake>ONNX<\/fake> inference passed}" --pinned
check 1 "${valid/native-face-model-pinned/native-face-model}" --pinned
