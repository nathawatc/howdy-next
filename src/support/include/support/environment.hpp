#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace howdy::native::environment {

	// Own the result. An empty value is distinct from an absent or invalid key.
	[[nodiscard]] auto GetEnv(std::string_view name) -> std::optional<std::string>;
	[[nodiscard]] auto SecureGetEnv(std::string_view name) -> std::optional<std::string>;

	[[nodiscard]] auto HasEnv(const char *name) noexcept -> bool;
	[[nodiscard]] auto EnvMatches(const char *name, std::string_view expected) noexcept -> bool;

	// The caller owns process initialization and excludes concurrent environment access.
	[[nodiscard]] auto SetEnv(std::string_view name, std::string_view value) -> std::error_code;
	[[nodiscard]] auto UnsetEnv(std::string_view name) -> std::error_code;

}  // namespace howdy::native::environment
