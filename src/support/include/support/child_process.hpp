#pragma once

#include "base/absolute_path.hpp"
#include "support/privilege_drop.hpp"

#include <cstdint>
#include <span>
#include <string>

namespace howdy::native {

	enum class ChildStatus : std::uint8_t {
		kInvalidRequest,
		kSpawnFailed,
		kExited,
		kSignalled,
		kStatusLost,
	};

	struct ChildOutcome {
		ChildStatus status = ChildStatus::kInvalidRequest;
		int         code   = 0;
	};

	struct ChildCommand {
		const AbsolutePath          *program;
		std::span<const std::string> arguments;
		std::span<const std::string> environment;
	};

	[[nodiscard]] auto RunChildAsUser(const PermanentlyDroppedPrivileges &privileges,
	                                  const ChildCommand                 &command) -> ChildOutcome;

}  // namespace howdy::native
