#pragma once

#include "base/absolute_path.hpp"
#include "base/path_component.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "support/trust_policy.hpp"

#include <cstdint>
#include <expected>
#include <utility>

namespace howdy::native {

	enum class SecureOpenErrorKind : std::uint8_t {
		kInvalidTarget,
		kSystem,
		kWrongType,
		kWrongOwner,
		kForbiddenMode,
		kLinkCount,
		kUnlinked,
		kEmptyFile,
		kWrongAccess,
		kMissingCloseOnExec,
		kPathReplaced,
	};

	struct SecureOpenError {
		SecureOpenErrorKind kind         = SecureOpenErrorKind::kInvalidTarget;
		int                 error_number = 0;
	};

	class ValidatedDirFd;

	[[nodiscard]] auto
	OpenValidatedDirectory(const AbsolutePath &path, const TrustPolicy &policy,
	                       const file_security_internal::ValidationRoot &root = {})
	    -> std::expected<ValidatedDirFd, SecureOpenError>;

	class ValidatedDirFd final {
	public:
		[[nodiscard]] auto Get() const noexcept -> int {
			return fd_.Get();
		}

	private:
		friend auto OpenValidatedDirectory(const AbsolutePath &path, const TrustPolicy &policy,
		                                   const file_security_internal::ValidationRoot &root)
		    -> std::expected<ValidatedDirFd, SecureOpenError>;

		explicit ValidatedDirFd(ScopedFd fd) noexcept
		    : fd_(std::move(fd)) {}

		ScopedFd fd_;
	};

	enum class ValidatedAccess : std::uint8_t {
		kReadOnly,
		kReadWrite,
	};

	template <ValidatedAccess access> class ValidatedFileFd;

	template <ValidatedAccess access>
	[[nodiscard]] auto AdoptValidatedFile(ScopedFd &&fd, const TrustPolicy &policy)
	    -> std::expected<ValidatedFileFd<access>, SecureOpenError>;

	template <ValidatedAccess access> class ValidatedFileFd final {
	public:
		[[nodiscard]] auto Get() const noexcept -> int {
			return fd_.Get();
		}

		[[nodiscard]] auto Descriptor() const noexcept -> const ScopedFd & {
			return fd_;
		}

	private:
		friend auto AdoptValidatedFile<access>(ScopedFd &&fd, const TrustPolicy &policy)
		    -> std::expected<ValidatedFileFd<access>, SecureOpenError>;

		explicit ValidatedFileFd(ScopedFd fd) noexcept
		    : fd_(std::move(fd)) {}

		ScopedFd fd_;
	};

	template <ValidatedAccess access>
	[[nodiscard]] auto OpenValidatedFile(const ValidatedDirFd &directory, const PathComponent &name,
	                                     const TrustPolicy &policy)
	    -> std::expected<ValidatedFileFd<access>, SecureOpenError>;

	class ValidatedLock;

	[[nodiscard]] auto AcquireValidatedLock(const ValidatedDirFd &directory,
	                                        const PathComponent &name, TrustPolicy policy)
	    -> std::expected<ValidatedLock, SecureOpenError>;

	class ValidatedLock final {
	public:
		[[nodiscard]] auto Get() const noexcept -> int {
			return fd_.Get();
		}

	private:
		friend auto AcquireValidatedLock(const ValidatedDirFd &directory, const PathComponent &name,
		                                 TrustPolicy policy)
		    -> std::expected<ValidatedLock, SecureOpenError>;

		explicit ValidatedLock(ValidatedFileFd<ValidatedAccess::kReadWrite> fd) noexcept
		    : fd_(std::move(fd)) {}

		ValidatedFileFd<ValidatedAccess::kReadWrite> fd_;
	};

}  // namespace howdy::native
