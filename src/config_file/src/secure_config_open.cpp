#include "config_file/secure_config_open.hpp"

#include "base/absolute_path.hpp"
#include "base/error_message.hpp"
#include "config_file/verified_config_fd.hpp"
#include "secure_config_open/internal.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <cerrno>
#include <expected>
#include <filesystem>
#include <optional>
#include <utility>

#include <fcntl.h>

#include <sys/types.h>

namespace howdy::native {

	namespace {

		template <typename Result> struct OpenAttempt {
			Result result;
			bool   replaced = false;
		};

		auto OpenConfigWithRetries(const std::filesystem::path &path, const auto &check) {
			for (int reopen = 0;; ++reopen) {
				ScopedFd  fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
				const int open_error = fd.Valid() ? 0 : errno;
				if (const auto *hook = config_file_internal::AfterOpenHook();
				    fd.Valid() && hook != nullptr && *hook) {
					(*hook)();
				}
				auto attempt = check(std::move(fd), open_error);
				if (!attempt.replaced || reopen == kMaxConfigReopens) {
					return std::move(attempt.result);
				}
			}
		}

	}  // namespace

	auto OpenSecureConfigForRead(const std::filesystem::path                  &config_path,
	                             std::optional<uid_t>                          owner_uid,
	                             const file_security_internal::ValidationRoot &validation_root)
	    -> SecureConfigOpenResult {
		return OpenConfigWithRetries(
		    config_path, [&](ScopedFd fd, int open_error) -> OpenAttempt<SecureConfigOpenResult> {
			    if (!fd.Valid()) {
				    return {.result = {.open_error = open_error}};
			    }
			    auto security =
			        CheckSecureConfigFd(fd.Get(), config_path, owner_uid, validation_root);
			    const bool replaced = !security.ok && ConfigFdWasReplaced(fd.Get());
			    return {
			        .result   = {.fd = std::move(fd), .security = std::move(security)},
			        .replaced = replaced,
			    };
		    });
	}

	auto VerifyInheritedConfigFd(ScopedFd &&fd, uid_t owner_uid)
	    -> std::expected<VerifiedConfigFd, SecureOpenError> {
		auto verified =
		    AdoptValidatedFile<ValidatedAccess::kReadOnly>(std::move(fd), {.owner = owner_uid});
		if (!verified) {
			return std::unexpected(verified.error());
		}
		// Config contents, including an empty file, are diagnosed by the reader.
		return VerifiedConfigFd(std::move(*verified));
	}

	auto OpenSecureConfigForRead(const AbsolutePath &config_path, uid_t owner_uid,
	                             const file_security_internal::ValidationRoot &validation_root)
	    -> std::expected<VerifiedConfigFd, ConfigPathCheckResult> {
		using Result     = std::expected<VerifiedConfigFd, ConfigPathCheckResult>;
		const auto &path = config_path.Path();
		return OpenConfigWithRetries(path, [&](ScopedFd fd, int open_error) -> OpenAttempt<Result> {
			if (!fd.Valid()) {
				return {
				    .result = std::unexpected(ApplyConfigAccessErrorHint(ConfigPathCheckResult{
				        .error_message = "Failed to open Config file: " + path.string() + " (" +
						                 SystemErrorMessage(open_error) + ")",
				        .error_code    = open_error,
				    })),
				};
			}
			auto parents = CheckSecureRootOwnedFileParent(
			    path, {.directory = "Config directory", .file = kConfigFileLabel}, owner_uid,
			    validation_root);
			if (!parents.ok) {
				return {.result = std::unexpected(ApplyConfigAccessErrorHint(std::move(parents)))};
			}
			auto verified = VerifyInheritedConfigFd(std::move(fd), owner_uid);
			if (verified) {
				return {.result = std::move(*verified)};
			}

			const auto error = verified.error();
			return {
			    .result   = std::unexpected(ConfigPathCheckResult{
			        .error_message = "Failed to verify opened Config file: " + path.string(),
			        .error_code    = error.error_number,
			    }),
			    .replaced = error.kind == SecureOpenErrorKind::kUnlinked,
			};
		});
	}

}  // namespace howdy::native
