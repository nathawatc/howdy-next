#pragma once

#include "base/path_component.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace howdy::native {

	// An absolute path already in its one spelling: starts with '/', no NUL, no empty, "." or ".."
	// components, no trailing '/' except for "/" itself. Parsing never normalizes: a path that
	// would need it is rejected, so every holder sees exactly what a caller wrote.
	class AbsolutePath {
	public:
		[[nodiscard]] static auto Parse(std::string_view text) -> std::optional<AbsolutePath> {
			if (!text.starts_with('/') || text.contains('\0')) {
				return std::nullopt;
			}
			if (text == "/") {
				return AbsolutePath(std::filesystem::path("/"));
			}
			if (text.ends_with('/')) {
				return std::nullopt;
			}
			std::string_view rest = text.substr(1);
			while (!rest.empty()) {
				const auto separator = rest.find('/');
				const auto component = rest.substr(0, separator);
				if (component.empty() || component == "." || component == "..") {
					return std::nullopt;
				}
				rest = separator == std::string_view::npos ? std::string_view{}
				                                           : rest.substr(separator + 1);
			}
			return AbsolutePath(std::filesystem::path(std::string(text)));
		}

		[[nodiscard]] auto Path() const -> const std::filesystem::path & {
			return path_;
		}

		[[nodiscard]] auto Join(const PathComponent &name) const -> AbsolutePath {
			return AbsolutePath(path_ / name.View());
		}

		// Returns the parent directory for any non-root path, or std::nullopt for "/".
		[[nodiscard]] auto Parent() const -> std::optional<AbsolutePath> {
			const auto &native = path_.native();
			if (native == "/") {
				return std::nullopt;
			}
			const auto slash = native.rfind('/');
			return AbsolutePath(
			    std::filesystem::path(slash == 0 ? std::string("/") : native.substr(0, slash)));
		}

		// Returns the final path component for any non-root path, or std::nullopt for "/".
		[[nodiscard]] auto Leaf() const -> std::optional<PathComponent> {
			const auto &native = path_.native();
			if (native == "/") {
				return std::nullopt;
			}
			const auto slash = native.rfind('/');
			return PathComponent::Parse(std::string_view(native).substr(slash + 1));
		}

	private:
		explicit AbsolutePath(std::filesystem::path path)
		    : path_(std::move(path)) {}

		std::filesystem::path path_;
	};

}  // namespace howdy::native
