#include "support/secure_open.hpp"

#include "base/absolute_path.hpp"
#include "base/bit_flags.hpp"
#include "base/path_component.hpp"
#include "file_security/internal.hpp"
#include "support/eintr.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "support/trust_policy.hpp"
#include "syscalls/internal.hpp"

#include <cerrno>
#include <expected>
#include <utility>

#include <fcntl.h>

#include <sys/file.h>
#include <sys/stat.h>

namespace howdy::native {

	namespace {

		auto Refuse(SecureOpenErrorKind kind) -> std::unexpected<SecureOpenError> {
			return std::unexpected(SecureOpenError{.kind = kind});
		}

		auto SystemError() -> std::unexpected<SecureOpenError> {
			return std::unexpected(SecureOpenError{
			    .kind         = SecureOpenErrorKind::kSystem,
			    .error_number = errno,
			});
		}

		auto CheckOwnerAndMode(const struct stat &info, const TrustPolicy &policy)
		    -> std::expected<void, SecureOpenError> {
			if (policy.owner && info.st_uid != *policy.owner) {
				return Refuse(SecureOpenErrorKind::kWrongOwner);
			}
			if (HasAnyBits(info.st_mode, policy.forbidden_mode)) {
				return Refuse(SecureOpenErrorKind::kForbiddenMode);
			}
			return {};
		}

		auto InspectRegularFile(const struct stat &info, const TrustPolicy &policy)
		    -> std::expected<void, SecureOpenError> {
			if (!S_ISREG(info.st_mode)) {
				return Refuse(SecureOpenErrorKind::kWrongType);
			}
			if (const auto checked = CheckOwnerAndMode(info, policy); !checked) {
				return std::unexpected(checked.error());
			}
			if (info.st_nlink != 1) {
				return Refuse(info.st_nlink == 0 ? SecureOpenErrorKind::kUnlinked
				                                 : SecureOpenErrorKind::kLinkCount);
			}
			if (!policy.allow_empty && info.st_size == 0) {
				return Refuse(SecureOpenErrorKind::kEmptyFile);
			}
			return {};
		}

		auto OpenDirectory(syscalls::PathAt path, const TrustPolicy &policy)
		    -> std::expected<ScopedFd, SecureOpenError> {
			ScopedFd fd(syscalls::Openat(
			    path, CombineBitsAs<int>(O_RDONLY, O_DIRECTORY, O_CLOEXEC, O_NOFOLLOW)));
			if (!fd.Valid()) {
				return SystemError();
			}
			struct stat info{};
			if (syscalls::Fstat(fd.Get(), &info) != 0) {
				return SystemError();
			}
			if (const auto checked = CheckOwnerAndMode(info, policy); !checked) {
				return std::unexpected(checked.error());
			}
			return fd;
		}

		template <ValidatedAccess access> constexpr auto OpenMode() -> int {
			if constexpr (access == ValidatedAccess::kReadOnly) {
				return O_RDONLY;
			}
			return O_RDWR;
		}

	}  // namespace

	auto OpenValidatedDirectory(const AbsolutePath &path, const TrustPolicy &policy,
	                            const file_security_internal::ValidationRoot &root)
	    -> std::expected<ValidatedDirFd, SecureOpenError> {
		const auto target =
		    file_security_internal::TreeTarget::Parse(path.Path(), "directory", root);
		if (!target) {
			return Refuse(SecureOpenErrorKind::kInvalidTarget);
		}
		auto current =
		    OpenDirectory({.directory_fd = AT_FDCWD, .path = target->Root().c_str()}, policy);
		for (const auto &component : target->Relative()) {
			if (!current) {
				return std::unexpected(current.error());
			}
			current =
			    OpenDirectory({.directory_fd = current->Get(), .path = component.c_str()}, policy);
		}
		if (!current) {
			return std::unexpected(current.error());
		}
		return ValidatedDirFd(std::move(*current));
	}

	template <ValidatedAccess access>
	auto AdoptValidatedFile(ScopedFd &&fd, const TrustPolicy &policy)
	    -> std::expected<ValidatedFileFd<access>, SecureOpenError> {
		ScopedFd  owned(std::move(fd));
		const int descriptor_flags = syscalls::FcntlGetDescriptorFlags(owned.Get());
		if (descriptor_flags < 0) {
			return SystemError();
		}
		if (!HasAnyBits(descriptor_flags, FD_CLOEXEC)) {
			return Refuse(SecureOpenErrorKind::kMissingCloseOnExec);
		}
		const int access_flags = syscalls::FcntlGetFlags(owned.Get());
		if (access_flags < 0) {
			return SystemError();
		}
		if (HasAnyBits(access_flags, O_PATH) ||
		    MaskedBits(access_flags, O_ACCMODE) != BitRepresentation(OpenMode<access>())) {
			return Refuse(SecureOpenErrorKind::kWrongAccess);
		}
		struct stat info{};
		if (syscalls::Fstat(owned.Get(), &info) != 0) {
			return SystemError();
		}
		if (const auto checked = InspectRegularFile(info, policy); !checked) {
			return std::unexpected(checked.error());
		}
		return ValidatedFileFd<access>(std::move(owned));
	}

	template <ValidatedAccess access>
	auto OpenValidatedFile(const ValidatedDirFd &directory, const PathComponent &name,
	                       const TrustPolicy &policy)
	    -> std::expected<ValidatedFileFd<access>, SecureOpenError> {
		// O_NONBLOCK keeps an unexpected FIFO from blocking before we can check its type.
		ScopedFd fd(syscalls::Openat(
		    {.directory_fd = directory.Get(), .path = name.CStr()},
		    CombineBitsAs<int>(OpenMode<access>(), O_CLOEXEC, O_NOFOLLOW, O_NONBLOCK)));
		if (!fd.Valid()) {
			return SystemError();
		}
		return AdoptValidatedFile<access>(std::move(fd), policy);
	}

	auto AcquireValidatedLock(const ValidatedDirFd &directory, const PathComponent &name,
	                          TrustPolicy policy) -> std::expected<ValidatedLock, SecureOpenError> {
		using enum ValidatedAccess;
		const syscalls::PathAt slot{
		    .directory_fd = directory.Get(),
		    .path         = name.CStr(),
		};
		constexpr int flags = CombineBitsAs<int>(O_RDWR, O_CLOEXEC, O_NOFOLLOW, O_NONBLOCK);
		ScopedFd      fd(
		    syscalls::Openat(slot, CombineBitsAs<int>(flags, O_CREAT, O_EXCL), S_IRUSR | S_IWUSR));
		if (!fd.Valid() && errno == EEXIST) {
			fd.Reset(syscalls::Openat(slot, flags));
		}
		if (!fd.Valid()) {
			return SystemError();
		}
		auto validated = AdoptValidatedFile<kReadWrite>(std::move(fd), policy);
		if (!validated) {
			return std::unexpected(validated.error());
		}
		const int lock_fd = validated->Get();
		if (RetryOnEintr([lock_fd] -> int {
			    return syscalls::Flock(lock_fd, LOCK_EX);
		    }) != 0) {
			return SystemError();
		}

		struct stat locked{};
		struct stat named{};
		if (syscalls::Fstat(lock_fd, &locked) != 0 ||
		    syscalls::Fstatat(slot, &named, AT_SYMLINK_NOFOLLOW) != 0) {
			return SystemError();
		}
		if (locked.st_dev != named.st_dev || locked.st_ino != named.st_ino) {
			return Refuse(SecureOpenErrorKind::kPathReplaced);
		}
		if (const auto checked = InspectRegularFile(locked, policy); !checked) {
			return std::unexpected(checked.error());
		}
		return ValidatedLock(std::move(*validated));
	}

	template auto AdoptValidatedFile<ValidatedAccess::kReadOnly>(ScopedFd &&, const TrustPolicy &)
	    -> std::expected<ValidatedFileFd<ValidatedAccess::kReadOnly>, SecureOpenError>;
	template auto AdoptValidatedFile<ValidatedAccess::kReadWrite>(ScopedFd &&, const TrustPolicy &)
	    -> std::expected<ValidatedFileFd<ValidatedAccess::kReadWrite>, SecureOpenError>;
	template auto OpenValidatedFile<ValidatedAccess::kReadOnly>(const ValidatedDirFd &,
	                                                            const PathComponent &,
	                                                            const TrustPolicy &)
	    -> std::expected<ValidatedFileFd<ValidatedAccess::kReadOnly>, SecureOpenError>;
	template auto OpenValidatedFile<ValidatedAccess::kReadWrite>(const ValidatedDirFd &,
	                                                             const PathComponent &,
	                                                             const TrustPolicy &)
	    -> std::expected<ValidatedFileFd<ValidatedAccess::kReadWrite>, SecureOpenError>;

}  // namespace howdy::native
