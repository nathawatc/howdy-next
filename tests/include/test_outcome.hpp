#pragma once

#include <iostream>
#include <string_view>

namespace howdy::test {

	inline constexpr int kSkip = 77;

	struct SkipResult {
		int exit_code;
	};

	[[nodiscard]] inline auto Skip(std::string_view reason, bool ok = true) -> SkipResult {
		if (!ok || reason.empty()) {
			std::cerr << "FAIL: cannot skip after failure or without a reason\n";
			return {.exit_code = 1};
		}
		std::cerr << "SKIP: " << reason << '\n';
		return {.exit_code = kSkip};
	}

}  // namespace howdy::test
