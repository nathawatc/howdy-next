#include "support/environment.hpp"

#include "syscalls/internal.hpp"

#include <cerrno>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <stdlib.h>

namespace howdy::native::environment {
	namespace {

		auto ValidName(std::string_view name) -> bool {
			return !name.empty() && !name.contains('=') && !name.contains('\0');
		}

		auto ReadEnv(std::string_view name, auto lookup) -> std::optional<std::string> {
			if (!ValidName(name)) {
				return std::nullopt;
			}
			const std::string key(name);
			if (const char *value = lookup(key.c_str()); value != nullptr) {
				return std::string(value);
			}
			return std::nullopt;
		}

	}  // namespace

	auto GetEnv(std::string_view name) -> std::optional<std::string> {
		return ReadEnv(name, ::getenv);
	}

	auto SecureGetEnv(std::string_view name) -> std::optional<std::string> {
		return ReadEnv(name, ::secure_getenv);
	}

	auto HasEnv(const char *name) noexcept -> bool {
		return name != nullptr && ValidName(name) && ::getenv(name) != nullptr;
	}

	auto EnvMatches(const char *name, std::string_view expected) noexcept -> bool {
		const char *value = name != nullptr && ValidName(name) ? ::getenv(name) : nullptr;
		return value != nullptr && std::string_view(value) == expected;
	}

	auto SetEnv(std::string_view name, std::string_view value) -> std::error_code {
		if (!ValidName(name) || value.contains('\0')) {
			return std::make_error_code(std::errc::invalid_argument);
		}
		const std::string key(name);
		const std::string data(value);
		if (syscalls::Setenv(key.c_str(), data.c_str()) != 0) {
			return {errno, std::generic_category()};
		}
		return {};
	}

	auto UnsetEnv(std::string_view name) -> std::error_code {
		if (!ValidName(name)) {
			return std::make_error_code(std::errc::invalid_argument);
		}
		const std::string key(name);
		if (syscalls::Unsetenv(key.c_str()) != 0) {
			return {errno, std::generic_category()};
		}
		return {};
	}

}  // namespace howdy::native::environment
