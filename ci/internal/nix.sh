#!/usr/bin/env bash
set -Eeuo pipefail

fail() {
	echo "Nix CI image is stale or incomplete: $*" >&2
	exit 1
}

check_prebuilt() {
	local metadata=/etc/howdy-nix-ci/dependencies expected inputs
	[[ -r $metadata ]] || fail "Missing dependency metadata."
	expected=$(nix eval "${options[@]}" --raw \
		.#packages.x86_64-linux.ci-dependencies.outPath) || fail "Cannot evaluate dependencies offline."
	[[ $expected == "$(< "$metadata")" ]] || fail "Dependency set changed."

	inputs=$(nix derivation show "${options[@]}" .#packages.x86_64-linux.howdy-next \
		| jq -er '[.derivations[].inputs.drvs | to_entries[] |
			"/nix/store/" + .key + "^" + (.value.outputs | join(","))] |
			unique | .[]') || fail "Cannot inspect package dependencies."
	printf '%s\n' "$inputs" | nix build "${options[@]}" --no-link \
		--max-jobs 0 --stdin || fail "A required build input is not prebuilt."
	echo "Prebuilt dependencies verified."
}

logs=${HOWDY_CI_ARTIFACTS:-/tmp/ci-artifacts}/nix
mkdir -p "$logs"
{
	nix --version
	git --version
	jq --version
} 2>&1 | tee "$logs/versions.txt"
options=(--offline --no-update-lock-file)
check_prebuilt 2>&1 | tee "$logs/check-prebuilt.log"
nix flake check "${options[@]}" --no-build --all-systems 2>&1 | tee "$logs/flake-check.log"
nix build "${options[@]}" --no-link --max-jobs auto --print-build-logs \
	.#checks.x86_64-linux.package 2>&1 | tee "$logs/package.log"
