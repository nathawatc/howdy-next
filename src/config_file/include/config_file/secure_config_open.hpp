#pragma once

#include "base/absolute_path.hpp"
#include "config_file/verified_config_fd.hpp"
#include "support/credentials.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"

#include <cerrno>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include <sys/types.h>

namespace howdy::native {

	inline constexpr auto kConfigFileLabel = "Config file";

	using ConfigPathCheckResult = SecurePathCheckResult;

	enum class ConfigFileOpenStage : std::uint8_t {
		kOpen,
		kVerify,
	};

	struct ConfigFileOpenError {
		ConfigFileOpenStage   stage = ConfigFileOpenStage::kVerify;
		ConfigPathCheckResult diagnostic;
	};

	[[nodiscard]] auto ParseConfigFilePath(std::string_view path)
	    -> std::expected<AbsolutePath, ConfigPathCheckResult>;

	[[nodiscard]] inline auto ConfigAccessErrorHint(int error_code) -> std::string {
		if (error_code != EACCES || credentials::EffectiveUid() == 0) {
			return {};
		}

		return "; process uid=" + std::to_string(credentials::RealUid()) +
		       " euid=" + std::to_string(credentials::EffectiveUid()) +
		       " cannot inspect the restricted Howdy config path. PAM consumers such "
		       "as lock screens must call pam_howdy from a privileged authentication "
		       "helper; do not make /etc/howdy or config.ini world-readable";
	}

	[[nodiscard]] inline auto ApplyConfigAccessErrorHint(ConfigPathCheckResult result)
	    -> ConfigPathCheckResult {
		if (!result.ok) {
			result.error_message += ConfigAccessErrorHint(result.error_code);
		}
		return result;
	}

	[[nodiscard]] inline auto
	CheckSecureConfigPath(const AbsolutePath &config_path, const std::optional<uid_t> owner_uid,
	                      const file_security_internal::ValidationRoot &validation_root = {})
	    -> ConfigPathCheckResult {
		return ApplyConfigAccessErrorHint(CheckSecureRootOwnedFileWithDirectory(
		    config_path.Path(), {.directory = "Config directory", .file = kConfigFileLabel},
		    owner_uid, validation_root));
	}

	// How many times a reader opens the config again after finding it replaced; each look follows
	// a write that replaced it, so the bound only stops a stream of writes from starving a reader.
	inline constexpr int kMaxConfigReopens = 4;

	[[nodiscard]] auto
	OpenSecureConfigForRead(const AbsolutePath &config_path, std::optional<uid_t> owner_uid,
	                        const file_security_internal::ValidationRoot &validation_root = {})
	    -> std::expected<VerifiedConfigFd, ConfigFileOpenError>;

}  // namespace howdy::native
