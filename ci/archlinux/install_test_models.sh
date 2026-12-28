#!/usr/bin/env bash
set -euo pipefail

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

g++ -std=c++23 -I/tmp /tmp/model_pins.cpp -o "$work/pins"

mkdir -m 0755 -- "$1"
"$work/pins" | while read -r name url size sha256; do
	if [[ ! $name =~ ^[a-zA-Z0-9_-]+\.onnx$ || ! $size =~ ^[1-9][0-9]*$ || ! $sha256 =~ ^[0-9a-f]{64}$ ]]; then
		echo "Invalid OpenCV model manifest entry: $name" >&2
		exit 1
	fi
	echo "Fetching $name"
	curl -q --fail --silent --show-error --location --proto '=https' --retry 3 \
		--max-time 120 --max-filesize "$size" --output "$work/$name" -- "$url"
	if [[ $(stat -c %s "$work/$name") != "$size" ]]; then
		echo "Size mismatch for $name (expected $size bytes)" >&2
		exit 1
	fi
	printf '%s  %s\n' "$sha256" "$work/$name" | sha256sum --check -
	install -m 0644 "$work/$name" "$1/$name"
done
