#!/usr/bin/env bash
set -euo pipefail

if ((EUID == 0)); then
	exec bash ci/run.sh bash "$0"
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export HOWDY_CI_ARTIFACTS=$work

run=(bash ci/run.sh --log)
status=0
"${run[@]}" command.log bash -c '((EUID != 0)) || exit 1; echo out; echo err >&2; exit 23' > "$work/output" || status=$?
[[ $status == 23 && $(< "$work/output") == $'out\nerr' ]]
[[ $(< "$work/command.log") == "$(< "$work/output")" ]]
mkdir "$work/fuzzer"
"${run[@]}" fuzzer/run.log true
[[ -f $work/fuzzer/run.log ]]
status=0
"${run[@]}" writer.log echo full > /dev/full 2> /dev/null || status=$?
[[ $status == 1 && $(< "$work/writer.log") == full ]]
ln -s "$work/command.log" "$work/link.log"
for name in command.log link.log missing/file.log; do
	status=0
	"${run[@]}" "$name" echo overwritten 2> /dev/null || status=$?
	[[ $status == 1 ]]
done
[[ $(< "$work/command.log") == $'out\nerr' ]]

# INV-MODEL-001: the image gate must reject bad fixtures before CTest.
script=$PWD/ci/test.sh
cd "$work"
mkdir -p build/debug/src/cli/tests
printf '#!%s\nexit 42\n' "$BASH" > build/debug/src/cli/tests/howdy_download_models_test
chmod +x build/debug/src/cli/tests/howdy_download_models_test
cmake() { :; }
ctest() { touch ran; }
export -f cmake ctest
status=0
HOWDY_FACE_MODEL_FIXTURE_DIR=$work bash "$script" image || status=$?
[[ $status == 42 && ! -e ran ]]
