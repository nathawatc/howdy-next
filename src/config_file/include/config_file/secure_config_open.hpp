#pragma once

#include "base/absolute_path.hpp"
#include "config_file/verified_config_fd.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"

#include <cerrno>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>

#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::native {

	inline constexpr auto kConfigFileLabel = "Config file";

	using ConfigPathCheckResult = SecurePathCheckResult;

	struct SecureConfigOpenResult {
		ScopedFd              fd;
		int                   open_error = 0;
		ConfigPathCheckResult security;
	};

	[[nodiscard]] inline auto ConfigAccessErrorHint(int error_code) -> std::string {
		if (error_code != EACCES || geteuid() == 0) {
			return {};
		}

		return "; process uid=" + std::to_string(getuid()) + " euid=" + std::to_string(geteuid()) +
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
	CheckSecureConfigFd(int fd, const std::filesystem::path &config_path,
	                    const std::optional<uid_t>                    owner_uid,
	                    const file_security_internal::ValidationRoot &validation_root = {})
	    -> ConfigPathCheckResult {
		return ApplyConfigAccessErrorHint(CheckSecureRootOwnedFdWithDirectory(
		    fd, config_path, {.directory = "Config directory", .file = kConfigFileLabel}, owner_uid,
		    validation_root));
	}

	[[nodiscard]] inline auto
	CheckSecureConfigPath(const std::filesystem::path                  &config_path,
	                      const std::optional<uid_t>                    owner_uid,
	                      const file_security_internal::ValidationRoot &validation_root = {})
	    -> ConfigPathCheckResult {
		return ApplyConfigAccessErrorHint(CheckSecureRootOwnedFileWithDirectory(
		    config_path, {.directory = "Config directory", .file = kConfigFileLabel}, owner_uid,
		    validation_root));
	}

	// How many times a reader opens the config again after finding it replaced; each look follows
	// a write that replaced it, so the bound only stops a stream of writes from starving a reader.
	inline constexpr int kMaxConfigReopens = 4;

	// Whether `fd` names a file that has lost its last link, as one a writer replaced since it was
	// opened. Such a file fails the security check; a second open finds the new one, which has to
	// pass it.
	[[nodiscard]] inline auto ConfigFdWasReplaced(int fd) -> bool {
		struct stat fd_stat{};
		return fstat(fd, &fd_stat) == 0 && fd_stat.st_nlink == 0;
	}

	[[nodiscard]] auto
	OpenSecureConfigForRead(const AbsolutePath &config_path, uid_t owner_uid,
	                        const file_security_internal::ValidationRoot &validation_root = {})
	    -> std::expected<VerifiedConfigFd, ConfigPathCheckResult>;

	// The one way to open the config for reading: by path with O_NOFOLLOW, then the file and its
	// ancestors are checked through the descriptor, so the checks vouch for what was opened. A
	// config replaced between the two is opened again, up to kMaxConfigReopens times. `fd` is set
	// only when the open succeeded; check `security.ok` before reading it.
	[[nodiscard]] auto
	OpenSecureConfigForRead(const std::filesystem::path                  &config_path,
	                        std::optional<uid_t>                          owner_uid,
	                        const file_security_internal::ValidationRoot &validation_root = {})
	    -> SecureConfigOpenResult;

}  // namespace howdy::native
