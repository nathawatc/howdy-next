#include "support/secure_open.hpp"

#include "base/absolute_path.hpp"
#include "base/bit_flags.hpp"
#include "base/error_message.hpp"
#include "base/path_component.hpp"
#include "file_security/internal.hpp"
#include "support/eintr.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "support/trust_policy.hpp"
#include "syscalls/internal.hpp"

#include <cerrno>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

#include <fcntl.h>

#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>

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
				return std::unexpected(SecureOpenError{
				    .kind          = SecureOpenErrorKind::kForbiddenMode,
				    .rejected_mode = info.st_mode,
				});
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

	auto DescribeSecureOpenError(const SecureOpenError &error, std::string_view label,
	                             const std::filesystem::path &display_path, uid_t owner)
	    -> std::string {
		using enum SecureOpenErrorKind;
		const auto describe = [&](std::string_view reason) -> std::string {
			return std::string(label) + " " + std::string(reason) + ": " + display_path.string();
		};
		switch (error.kind) {
			case kWrongType:
				return describe("must be a regular file");
			case kWrongOwner:
				return describe("must be owned by UID " + std::to_string(owner));
			case kForbiddenMode:
				if (HasAnyBits(error.rejected_mode, S_IWGRP)) {
					return describe("must not be group-writable");
				}
				if (HasAnyBits(error.rejected_mode, S_IWOTH)) {
					return describe("must not be world-writable");
				}
				return describe("has forbidden permission bits");
			case kLinkCount:
			case kUnlinked:
				return describe("must not be hard-linked or unlinked");
			case kEmptyFile:
				return describe("is empty");
			case kWrongAccess:
				return describe("must be open read-only");
			case kMissingCloseOnExec:
				return describe("is not close-on-exec");
			case kPathReplaced:
				return describe("changed while it was being opened");
			case kSystem:
				return describe("could not be inspected") + " (" +
				       SystemErrorMessage(error.error_number) + ")";
			case kInvalidTarget:
				return describe("has an invalid path");
		}
		return describe("did not pass verification");
	}

	namespace {

		// Nonblocking keeps an unexpected FIFO from stalling the subsequent type check.
		auto OpenNoFollow(const AbsolutePath &path, int access) -> std::expected<ScopedFd, int> {
			ScopedFd opened(
			    syscalls::Openat({.directory_fd = AT_FDCWD, .path = path.Path().c_str()},
				                 CombineBitsAs<int>(access, O_CLOEXEC, O_NOFOLLOW, O_NONBLOCK)));
			if (!opened.Valid()) {
				return std::unexpected(errno);
			}
			return opened;
		}

	}  // namespace

	auto OpenReadOnlyNoFollow(const AbsolutePath &path) -> std::expected<ScopedFd, int> {
		return OpenNoFollow(path, O_RDONLY);
	}

	auto OpenReadWriteNoFollow(const AbsolutePath &path) -> std::expected<ScopedFd, int> {
		return OpenNoFollow(path, O_RDWR);
	}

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
		if (syscalls::Fstat(lock_fd, &locked) != 0) {
			return SystemError();
		}
		if (syscalls::Fstatat(slot, &named, AT_SYMLINK_NOFOLLOW) != 0) {
			if (errno == ENOENT) {
				return Refuse(SecureOpenErrorKind::kPathReplaced);
			}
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

	auto ValidatedLock::StillNamedAt(const AbsolutePath &directory, const PathComponent &name) const
	    -> std::expected<bool, int> {
		const auto  path = directory.Path() / name.View();
		struct stat named{};
		if (syscalls::Fstatat({.directory_fd = AT_FDCWD, .path = path.c_str()}, &named,
		                      AT_SYMLINK_NOFOLLOW) != 0) {
			if (errno == ENOENT || errno == ENOTDIR) {
				return false;
			}
			return std::unexpected(errno);
		}
		struct stat locked{};
		if (syscalls::Fstat(Get(), &locked) != 0) {
			return std::unexpected(errno);
		}
		return locked.st_dev == named.st_dev && locked.st_ino == named.st_ino;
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
