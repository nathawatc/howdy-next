#include "config_file/secure_config_open.hpp"

#include "base/absolute_path.hpp"
#include "base/error_message.hpp"
#include "config_file/verified_config_fd.hpp"
#include "secure_config_open/internal.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <expected>
#include <optional>
#include <string_view>
#include <utility>

#include <sys/types.h>

namespace howdy::native {

	auto ParseConfigFilePath(std::string_view path)
	    -> std::expected<AbsolutePath, ConfigPathCheckResult> {
		if (auto parsed = AbsolutePath::Parse(path)) {
			return std::move(*parsed);
		}
		if (path.contains('\0')) {
			return std::unexpected(ConfigPathCheckResult{
			    .error_message = "Config file must not contain NUL",
			});
		}
		if (!path.starts_with('/')) {
			return std::unexpected(ConfigPathCheckResult{
			    .error_message = "Config file path must be absolute",
			});
		}
		return std::unexpected(ConfigPathCheckResult{
		    .error_message = "Config file path must not contain '.' or '..' components, repeated "
		                     "or trailing separators",
		});
	}

	auto VerifyInheritedConfigFd(ScopedFd &&fd, uid_t owner_uid)
	    -> std::expected<VerifiedConfigFd, SecureOpenError> {
		auto verified =
		    AdoptValidatedFile<ValidatedAccess::kReadOnly>(std::move(fd), {.owner = owner_uid});
		if (!verified) {
			return std::unexpected(verified.error());
		}
		return VerifiedConfigFd(std::move(*verified), owner_uid);
	}

	auto OpenSecureConfigForRead(const AbsolutePath &config_path, std::optional<uid_t> owner_uid,
	                             const file_security_internal::ValidationRoot &validation_root)
	    -> std::expected<VerifiedConfigFd, ConfigFileOpenError> {
		const auto &path = config_path.Path();
		for (int reopen = 0;; ++reopen) {
			auto fd = OpenReadOnlyNoFollow(config_path);
			if (!fd) {
				return std::unexpected(ConfigFileOpenError{
				    .stage      = ConfigFileOpenStage::kOpen,
				    .diagnostic = ApplyConfigAccessErrorHint(ConfigPathCheckResult{
				        .error_message = "Failed to open Config file: " + path.string() + " (" +
						                 SystemErrorMessage(fd.error()) + ")",
				        .error_code    = fd.error(),
				    }),
				});
			}
			if (const auto *hook = config_file_internal::AfterOpenHook();
			    hook != nullptr && *hook) {
				(*hook)();
			}
			auto parents = CheckSecureRootOwnedFileParent(
			    path, {.directory = "Config directory", .file = kConfigFileLabel}, owner_uid,
			    validation_root);
			if (!parents.ok) {
				return std::unexpected(ConfigFileOpenError{
				    .diagnostic = ApplyConfigAccessErrorHint(std::move(parents)),
				});
			}
			auto verified = AdoptValidatedFile<ValidatedAccess::kReadOnly>(std::move(*fd),
			                                                               {.owner = owner_uid});
			if (verified) {
				// The reader diagnoses damaged contents and empty config files.
				return VerifiedConfigFd(std::move(*verified), owner_uid);
			}
			const auto error = verified.error();
			if (error.kind != SecureOpenErrorKind::kUnlinked || reopen == kMaxConfigReopens) {
				return std::unexpected(ConfigFileOpenError{
				    .diagnostic =
				        ConfigPathCheckResult{
				            .error_message = DescribeSecureOpenError(error, kConfigFileLabel, path,
							                                         owner_uid.value_or(0)),
				            .error_code    = error.error_number,
				        },
				});
			}
		}
	}

}  // namespace howdy::native
