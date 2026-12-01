#pragma once

#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <expected>
#include <utility>

#include <sys/types.h>

namespace howdy::native {

	class VerifiedModelFd;

	[[nodiscard]] auto VerifyInheritedModelFd(ScopedFd &&fd, uid_t owner_uid)
	    -> std::expected<VerifiedModelFd, SecureOpenError>;

	class VerifiedModelFd final {
	public:
		[[nodiscard]] auto Descriptor() const noexcept -> const ScopedFd & {
			return fd_.Descriptor();
		}

	private:
		friend auto VerifyInheritedModelFd(ScopedFd &&fd, uid_t owner_uid)
		    -> std::expected<VerifiedModelFd, SecureOpenError>;

		explicit VerifiedModelFd(ValidatedFileFd<ValidatedAccess::kReadOnly> fd) noexcept
		    : fd_(std::move(fd)) {}

		ValidatedFileFd<ValidatedAccess::kReadOnly> fd_;
	};

}  // namespace howdy::native
