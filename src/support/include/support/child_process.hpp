#pragma once

#include "base/absolute_path.hpp"
#include "support/privilege_drop.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace howdy::native {

	enum class ChildStatus : std::uint8_t {
		kInvalidRequest,
		kSpawnFailed,
		kUnavailable,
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

	[[nodiscard]] auto IsSupportedEditorPreference(std::string_view editor) noexcept -> bool;

	struct ForegroundEditorCommand {
		std::string                  preference;
		std::span<const char *const> fallbacks;
		AbsolutePath                 edit_path;
	};

	// The single-threaded caller retains its credentials. The child obtains a permanent drop
	// proof before executing anything and returns launch errors separately from editor exits.
	[[nodiscard]] auto RunForegroundEditor(const ForegroundEditorCommand     &command,
	                                       const std::optional<InvokingUser> &invoking_user)
	    -> ChildOutcome;

}  // namespace howdy::native
