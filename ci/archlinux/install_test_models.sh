#!/usr/bin/env bash
set -euo pipefail

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Let C++ resolve the official list and adjacent URL literals instead of parsing the header.
g++ -std=c++23 -x c++ -include "$1" -o "$work/pins" - << 'CPP'
#include <print>

int main() {
	constexpr auto models = howdy::native::OfficialOpencvModels();
	static_assert(models.size() == 2 && models[0].filename != models[1].filename);
	for (const auto &model : models) {
		std::println("{} {} {} {}", model.filename, model.url, model.size, model.sha256);
	}
}
CPP

mkdir -m 0755 -- "$2"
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
	install -m 0644 "$work/$name" "$2/$name"
done
