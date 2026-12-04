#pragma once

#include "base/absolute_path.hpp"
#include "config_file/secure_config_open.hpp"
#include "config_schema/config_limits.hpp"
#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

#include <sys/types.h>

namespace howdy::native {
	inline constexpr auto kEditedConfigInstallFailedMessage = "Failed to install edited config";

	[[nodiscard]] inline auto
	ReadConfigFromFd(const ScopedFd                  &fd,
	                 const std::optional<std::size_t> max_bytes = kMaxConfigFileSize)
	    -> std::optional<std::string> {
		// A positional read from the start leaves the descriptor offset alone, which matters when
		// the descriptor was inherited and its open file description is shared.
		std::size_t read_limit = std::numeric_limits<std::size_t>::max();
		if (max_bytes.has_value() && *max_bytes < read_limit) {
			read_limit = *max_bytes + std::size_t{1};
		}
		const auto result =
		    ReadFdToStringBounded({.fd = fd.Get(), .max_bytes = read_limit, .offset = off_t{0}});
		if (result.read_error || (max_bytes.has_value() && result.output.size() > *max_bytes)) {
			return std::nullopt;
		}
		return result.output;
	}

	// Messages in the results below are for display only; decide on the status.
	enum class ConfigValidationStatus : std::uint8_t {
		kOk,
		kTooLarge,
		// Blank, or holding a NUL byte.
		kDamaged,
		kUnparsable,
		kInvalidSetting,
	};

	// Fail closed: a result that names no status never passes as a valid config.
	struct ConfigValidationResult {
		ConfigValidationStatus status = ConfigValidationStatus::kUnparsable;
		std::string            message;
	};

	enum class ConfigWriteStatus : std::uint8_t {
		kOk,
		// The option cannot be set, or not to this value.
		kInvalidRequest,
		// The current config is damaged or cannot be edited safely (a duplicate option, an
		// ambiguous continuation line), or the content to install is too large or damaged, does
		// not parse, or holds an invalid setting.
		kInvalidConfig,
		kInsecurePath,
		// The current config could not be opened, inspected or read.
		kReadFailed,
		kLockFailed,
		// The current config is no longer the content the caller started from.
		kStale,
		// The staged file could not be prepared.
		kStagingFailed,
		// Writing or renaming the staged file failed; the old config is in place.
		kInstallFailed,
		// Installed, but its directory was not synced: potentially committed.
		kDurabilityUncertain,
	};

	// Fail closed: a result that names no status is a failure.
	struct ConfigWriteResult {
		ConfigWriteStatus status = ConfigWriteStatus::kInstallFailed;
		std::string       message;
	};

	struct ConfigReplaceOptions {
		bool lock             = true;
		bool validate_runtime = true;
		// When set, the install is refused as kStale unless the current config still matches.
		const std::string                     *expected_current_content = nullptr;
		SyncParentDirectoryFn                  sync_parent              = SyncParentDirectory;
		file_security_internal::ValidationRoot validation_root{};
	};

	struct ConfigUpdateOptions {
		bool                                   lock             = true;
		bool                                   validate_runtime = true;
		file_security_internal::ValidationRoot validation_root{};
	};

	struct ConfigValueUpdate {
		std::string key;
		std::string value;
	};

	[[nodiscard]] auto ValidateConfigContent(const std::string &content) -> ConfigValidationResult;
	[[nodiscard]] auto ReplaceConfigContentAtomically(const AbsolutePath         &config_path,
	                                                  const std::string          &content,
	                                                  const ConfigReplaceOptions &options = {})
	    -> ConfigWriteResult;
	[[nodiscard]] auto UpdateConfigValue(const AbsolutePath        &config_path,
	                                     const ConfigValueUpdate   &update,
	                                     const ConfigUpdateOptions &options = {})
	    -> ConfigWriteResult;

}  // namespace howdy::native
