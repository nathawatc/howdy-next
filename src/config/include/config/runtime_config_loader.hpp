#pragma once

#include "base/absolute_path.hpp"
#include "config_file/verified_config_fd.hpp"
#include "config_schema/runtime_config.hpp"
#include "support/file_security/validation_root.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include <sys/types.h>

namespace howdy::native {

	enum class RuntimeConfigLoadStatus : std::uint8_t {
		kOk,
		kPathError,
		kParseError,
		kInvalidRuntimeValue,
	};

	struct RuntimeConfigLoadResult {
		bool                         ok     = false;
		RuntimeConfigLoadStatus      status = RuntimeConfigLoadStatus::kPathError;
		std::filesystem::path        path;
		std::optional<RuntimeConfig> config;
		std::string                  error_message;
		int                          error_code = 0;
	};

	[[nodiscard]] auto
	LoadRuntimeConfig(const AbsolutePath &config_path, std::optional<uid_t> owner_uid,
	                  const file_security_internal::ValidationRoot &validation_root = {})
	    -> RuntimeConfigLoadResult;
	// The read is positional. The display path contributes only to results and diagnostics.
	[[nodiscard]] auto LoadRuntimeConfigFromFd(const VerifiedConfigFd      &config,
	                                           const std::filesystem::path &display_path)
	    -> RuntimeConfigLoadResult;

}  // namespace howdy::native
