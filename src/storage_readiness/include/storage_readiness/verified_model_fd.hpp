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

		[[nodiscard]] auto TakeDescriptor() && noexcept -> ScopedFd {
			return std::move(fd_).TakeDescriptor();
		}

		[[nodiscard]] auto Owner() const noexcept -> uid_t {
			return owner_;
		}

	private:
		friend auto VerifyInheritedModelFd(ScopedFd &&fd, uid_t owner_uid)
		    -> std::expected<VerifiedModelFd, SecureOpenError>;

		VerifiedModelFd(ValidatedFileFd<ValidatedAccess::kReadOnly> fd, uid_t owner) noexcept
		    : fd_(std::move(fd))
		    , owner_(owner) {}

		ValidatedFileFd<ValidatedAccess::kReadOnly> fd_;
		uid_t                                       owner_;
	};

}  // namespace howdy::native
