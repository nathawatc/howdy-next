#pragma once

#include "base/absolute_path.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <expected>
#include <optional>
#include <utility>

#include <sys/types.h>

namespace howdy::native {

	class VerifiedConfigFd;
	struct ConfigFileOpenError;

	[[nodiscard]] auto VerifyInheritedConfigFd(ScopedFd &&fd, uid_t owner_uid)
	    -> std::expected<VerifiedConfigFd, SecureOpenError>;

	class VerifiedConfigFd final {
	public:
		[[nodiscard]] auto Descriptor() const noexcept -> const ScopedFd & {
			return fd_.Descriptor();
		}

		[[nodiscard]] auto TakeDescriptor() && noexcept -> ScopedFd {
			return std::move(fd_).TakeDescriptor();
		}

		[[nodiscard]] auto Owner() const noexcept -> std::optional<uid_t> {
			return owner_;
		}

	private:
		friend auto VerifyInheritedConfigFd(ScopedFd &&fd, uid_t owner_uid)
		    -> std::expected<VerifiedConfigFd, SecureOpenError>;

		friend auto OpenSecureConfigForRead(const AbsolutePath &path, std::optional<uid_t> owner,
		                                    const file_security_internal::ValidationRoot &root)
		    -> std::expected<VerifiedConfigFd, ConfigFileOpenError>;

		VerifiedConfigFd(ValidatedFileFd<ValidatedAccess::kReadOnly> fd,
		                 std::optional<uid_t>                        owner) noexcept
		    : fd_(std::move(fd))
		    , owner_(owner) {}

		ValidatedFileFd<ValidatedAccess::kReadOnly> fd_;
		std::optional<uid_t>                        owner_;
	};

}  // namespace howdy::native
