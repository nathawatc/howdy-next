#pragma once

#include "module/caller_thread.hpp"

namespace howdy::pam::testing {

	struct CallerThreadAccess {
		[[nodiscard]] static auto Create() noexcept -> CallerThreadToken {
			return {};
		}
	};

	[[nodiscard]] inline auto TestThread() noexcept -> const CallerThreadToken & {
		thread_local const auto kToken = CallerThreadAccess::Create();
		return kToken;
	}

}  // namespace howdy::pam::testing
