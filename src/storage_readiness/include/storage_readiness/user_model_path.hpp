#pragma once

#include "base/absolute_path.hpp"
#include "base/path_component.hpp"
#include "base/user_names.hpp"

#include <optional>
#include <string>

namespace howdy::native {

	[[nodiscard]] inline auto ResolveUserModelPath(const AbsolutePath  &directory,
	                                               const ModelUserName &user)
	    -> std::optional<AbsolutePath> {
		if (user.Get().empty()) {
			return std::nullopt;
		}
		const auto name = PathComponent::Parse(user.Get() + std::string(kUserModelFileSuffix));
		return name ? std::optional(directory.Join(*name)) : std::nullopt;
	}

}  // namespace howdy::native
