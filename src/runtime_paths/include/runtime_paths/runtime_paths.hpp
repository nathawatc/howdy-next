#pragma once

#include "base/absolute_path.hpp"

#include <array>
#include <expected>
#include <filesystem>

namespace howdy::native {

	inline constexpr const char *kConfigPathEnvVar    = "HOWDY_CONFIG";
	inline constexpr const char *kModelsDirEnvVar     = "HOWDY_MODELS_DIR";
	inline constexpr const char *kUserModelsDirEnvVar = "HOWDY_USER_MODELS_DIR";
	inline constexpr const char *kLogPathEnvVar       = "HOWDY_LOG_PATH";
	inline constexpr std::array  kRuntimePathOverrideEnvVars{
	    kConfigPathEnvVar,
	    kModelsDirEnvVar,
	    kUserModelsDirEnvVar,
	    kLogPathEnvVar,
	};

	// An invalid absolute override is retained only for the caller's error message.
	using RuntimePathResult = std::expected<AbsolutePath, std::filesystem::path>;

	[[nodiscard]] auto ResolveConfigPath() -> RuntimePathResult;
	[[nodiscard]] auto ResolveModelsDir() -> RuntimePathResult;
	[[nodiscard]] auto ResolveUserModelsDir() -> RuntimePathResult;
	[[nodiscard]] auto ResolveLogPath() -> RuntimePathResult;

}  // namespace howdy::native
