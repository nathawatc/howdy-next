#pragma once

#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <expected>
#include <utility>

#include <sys/types.h>

namespace howdy::native {

	class VerifiedConfigFd;

	[[nodiscard]] auto VerifyInheritedConfigFd(ScopedFd &&fd, uid_t owner_uid)
	    -> std::expected<VerifiedConfigFd, SecureOpenError>;

	class VerifiedConfigFd final {
	public:
		[[nodiscard]] auto Descriptor() const noexcept -> const ScopedFd & {
			return fd_.Descriptor();
		}

	private:
		friend auto VerifyInheritedConfigFd(ScopedFd &&fd, uid_t owner_uid)
		    -> std::expected<VerifiedConfigFd, SecureOpenError>;

		explicit VerifiedConfigFd(ValidatedFileFd<ValidatedAccess::kReadOnly> fd) noexcept
		    : fd_(std::move(fd)) {}

		ValidatedFileFd<ValidatedAccess::kReadOnly> fd_;
	};

}  // namespace howdy::native
