#pragma once

#include "base/user_names.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace howdy::native {

	[[nodiscard]] inline auto ResolveUserModelPath(const std::filesystem::path &base_dir,
	                                               const ModelUserName         &user)
	    -> std::optional<std::filesystem::path> {
		if (user.Get().empty()) {
			return std::nullopt;
		}
		return base_dir / (user.Get() + std::string(kUserModelFileSuffix));
	}

	[[nodiscard]] inline auto ResolveUserModelPath(const std::filesystem::path &base_dir,
	                                               std::string_view             user)
	    -> std::optional<std::filesystem::path> {
		const auto name = ModelUserName::Parse(user);
		return name ? ResolveUserModelPath(base_dir, *name) : std::nullopt;
	}

}  // namespace howdy::native
