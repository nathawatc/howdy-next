#pragma once

#include "base/absolute_path.hpp"
#include "base/user_names.hpp"

#include <cstdlib>
#include <string_view>
#include <utility>

namespace howdy::test {

	[[nodiscard]] inline auto RequireAbsoluteTestPath(std::string_view path)
	    -> native::AbsolutePath {
		auto parsed = native::AbsolutePath::Parse(path);
		if (!parsed) {
			std::abort();
		}
		return std::move(*parsed);
	}

	[[nodiscard]] inline auto RequireModelUser(std::string_view name) -> native::ModelUserName {
		auto parsed = native::ModelUserName::Parse(name);
		if (!parsed) {
			std::abort();
		}
		return std::move(*parsed);
	}

}  // namespace howdy::test
