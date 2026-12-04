#include "support/file_security.hpp"

#include "base/bit_flags.hpp"
#include "base/error_message.hpp"
#include "file_security/internal.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "syscalls/internal.hpp"

#include <cerrno>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::native {

	namespace {

		using file_security_internal::PathTarget;
		using file_security_internal::TreeTarget;
		using file_security_internal::TreeTargetKind;
		using file_security_internal::ValidationRoot;

		auto InspectFailure(std::string_view label, const std::filesystem::path &path,
		                    int error_code) -> SecurePathCheckResult {
			return {
			    .ok            = false,
			    .error_message = "Failed to inspect " + std::string(label) + ": " + path.string() +
				                 " (" + SystemErrorMessage(error_code) + ")",
			    .error_code    = error_code,
			};
		}

		auto Policy(std::string message) -> SecurePathCheckResult {
			return {.ok = false, .error_message = std::move(message), .error_code = 0};
		}

		auto IoFailure(std::string message, int error_code) -> SecurePathCheckResult {
			return {.ok = false, .error_message = std::move(message), .error_code = error_code};
		}

		auto CheckValidatedPath(const std::filesystem::path &path, SecurePathKind kind,
		                        std::string_view label, std::optional<uid_t> owner_uid)
		    -> SecurePathCheckResult {
			struct stat stat{};
			if (syscalls::Fstatat({.directory_fd = AT_FDCWD, .path = path.c_str()}, &stat,
			                      AT_SYMLINK_NOFOLLOW) != 0) {
				return InspectFailure(label, path, errno);
			}
			return CheckSecurePathStat(stat, kind, path, label, owner_uid);
		}

		auto CheckTreeTarget(const TreeTarget &target, std::string_view label,
		                     std::optional<uid_t> owner_uid) -> SecurePathCheckResult {
			auto current = target.Root();
			auto security =
			    CheckValidatedPath(current, SecurePathKind::kDirectory, label, owner_uid);
			if (!security.ok) {
				return security;
			}
			for (const auto &component : target.Relative()) {
				current /= component;
				security =
				    CheckValidatedPath(current, SecurePathKind::kDirectory, label, owner_uid);
				if (!security.ok) {
					return security;
				}
			}
			return {.ok = true};
		}

		struct DirectoryStep {
			const ScopedFd              *parent;
			const std::filesystem::path *component;
			const std::filesystem::path *component_path;
			mode_t                       mode;
		};

		struct TreePolicy {
			std::string_view     label;
			std::optional<uid_t> owner_uid;
		};

		auto EnterSecureDirectoryComponent(const DirectoryStep &step, const TreePolicy &policy)
		    -> std::pair<SecurePathCheckResult, ScopedFd> {
			constexpr int          dir_open_flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;
			const syscalls::PathAt at{
			    .directory_fd = step.parent->Get(),
			    .path         = step.component->c_str(),
			};
			const std::string label(policy.label);
			ScopedFd          next(syscalls::Openat(at, dir_open_flags));
			if (!next.Valid()) {
				const int open_error = errno;
				if (open_error != ENOENT) {
					struct stat current{};
					if (syscalls::Fstatat(at, &current, AT_SYMLINK_NOFOLLOW) == 0) {
						auto security = CheckSecurePathStat(current, SecurePathKind::kDirectory,
						                                    *step.component_path, policy.label,
						                                    policy.owner_uid);
						if (!security.ok) {
							return {std::move(security), {}};
						}
					}
					return {IoFailure("Failed to open " + label +
					                      " component: " + step.component_path->string(),
					                  open_error),
					        {}};
				}
				const bool created = syscalls::Mkdirat(at, step.mode) == 0;
				if (!created) {
					const int create_error = errno;
					if (create_error != EEXIST) {
						return {IoFailure("Failed to create " + label +
						                      " component: " + step.component_path->string(),
						                  create_error),
						        {}};
					}
				}
				next.Reset(syscalls::Openat(at, dir_open_flags));
				// Only chmod a directory we created; a raced EEXIST is validated below, not
				// modified.
				if (!next.Valid() || (created && syscalls::Fchmod(next.Get(), step.mode) != 0)) {
					const int secure_error = errno;
					return {IoFailure("Failed to secure " + label +
					                      " component: " + step.component_path->string(),
					                  secure_error),
					        {}};
				}
			}

			struct stat component_stat{};
			if (syscalls::Fstat(next.Get(), &component_stat) != 0) {
				const int stat_error = errno;
				return {IoFailure("Failed to stat " + label +
				                      " component: " + step.component_path->string(),
				                  stat_error),
				        {}};
			}
			auto security =
			    CheckSecurePathStat(component_stat, SecurePathKind::kDirectory,
				                    *step.component_path, policy.label, policy.owner_uid);
			if (!security.ok) {
				return {std::move(security), {}};
			}
			return {{.ok = true}, std::move(next)};
		}

	}  // namespace

	auto DefaultSecureOwnerUid() -> std::optional<uid_t> {
		if (geteuid() == 0) {
			return static_cast<uid_t>(0);
		}
		return std::nullopt;
	}

	auto SecurePathKindName(SecurePathKind kind) -> const char * {
		switch (kind) {
			case SecurePathKind::kRegularFile:
				return "regular file";
			case SecurePathKind::kDirectory:
				return "directory";
		}
		return "path";
	}

	auto CheckSecurePathStat(const struct stat &stat, SecurePathKind kind,
	                         const std::filesystem::path &path, std::string_view label,
	                         std::optional<uid_t> owner_uid) -> SecurePathCheckResult {
		const bool type_ok =
		    kind == SecurePathKind::kRegularFile ? S_ISREG(stat.st_mode) : S_ISDIR(stat.st_mode);
		if (!type_ok) {
			return Policy(std::string(label) + " must be a " + SecurePathKindName(kind) + ": " +
			              path.string());
		}
		if (owner_uid.has_value() && stat.st_uid != *owner_uid) {
			return Policy(std::string(label) + " must be owned by UID " +
			              std::to_string(*owner_uid) + ": " + path.string());
		}
		if ((stat.st_mode & S_IWGRP) != 0) {
			return Policy(std::string(label) + " must not be group-writable: " + path.string());
		}
		if ((stat.st_mode & S_IWOTH) != 0) {
			return Policy(std::string(label) + " must not be world-writable: " + path.string());
		}
		if (kind == SecurePathKind::kRegularFile && stat.st_nlink != 1) {
			return Policy(std::string(label) + " must not be hard-linked: " + path.string());
		}
		return {.ok = true, .error_message = {}, .error_code = 0};
	}

	auto CheckSecureFd(int fd, SecurePathKind kind, const std::filesystem::path &path,
	                   std::string_view label, std::optional<uid_t> owner_uid)
	    -> SecurePathCheckResult {
		struct stat stat{};
		if (fd < 0) {
			return InspectFailure(label, path, EBADF);
		}
		if (syscalls::Fstat(fd, &stat) != 0) {
			return InspectFailure(label, path, errno);
		}
		return CheckSecurePathStat(stat, kind, path, label, owner_uid);
	}

	auto CheckSecureRootOwnedFd(int fd, const std::filesystem::path &path, std::string_view label,
	                            std::optional<uid_t> owner_uid) -> SecurePathCheckResult {
		return CheckSecureFd(fd, SecurePathKind::kRegularFile, path, label, owner_uid);
	}

	auto CheckReadOnlyFd(int fd, const std::filesystem::path &path, std::string_view label)
	    -> SecurePathCheckResult {
		if (fd < 0) {
			return InspectFailure(label, path, EBADF);
		}
		const int flags = syscalls::FcntlGetFlags(fd);
		if (flags < 0) {
			return InspectFailure(label, path, errno);
		}
		if (HasAnyBits(flags, O_PATH) ||
		    MaskedBits(flags, O_ACCMODE) != BitRepresentation(O_RDONLY)) {
			return Policy(std::string(label) + " must be open read-only: " + path.string());
		}
		return {.ok = true, .error_message = {}, .error_code = 0};
	}

	auto CheckSecurePath(const std::filesystem::path &path, SecurePathKind kind,
	                     std::string_view label, std::optional<uid_t> owner_uid)
	    -> SecurePathCheckResult {
		const auto target =
		    PathTarget::Parse(path, label,
			                  kind == SecurePathKind::kRegularFile ? TreeTargetKind::kFile
			                                                       : TreeTargetKind::kDirectory);
		if (!target) {
			return target.error();
		}
		return CheckValidatedPath(target->Path(), kind, label, owner_uid);
	}

	auto CheckSecureRootOwnedFile(const std::filesystem::path &path, std::string_view label,
	                              std::optional<uid_t> owner_uid) -> SecurePathCheckResult {
		return CheckSecurePath(path, SecurePathKind::kRegularFile, label, owner_uid);
	}

	auto CheckSecureRootOwnedDirectory(const std::filesystem::path &path, std::string_view label,
	                                   std::optional<uid_t> owner_uid) -> SecurePathCheckResult {
		return CheckSecurePath(path, SecurePathKind::kDirectory, label, owner_uid);
	}

	auto CheckSecureRootOwnedDirectoryTree(const std::filesystem::path &path,
	                                       std::string_view label, std::optional<uid_t> owner_uid,
	                                       const ValidationRoot &validation_root)
	    -> SecurePathCheckResult {
		const auto target = TreeTarget::Parse(path, label, validation_root);
		if (!target) {
			return target.error();
		}
		return CheckTreeTarget(*target, label, owner_uid);
	}

	auto CreateSecureDirectoryTree(const std::filesystem::path &path, std::string_view label,
	                               mode_t leaf_mode, mode_t ancestor_mode,
	                               std::optional<uid_t>  owner_uid,
	                               const ValidationRoot &validation_root) -> SecurePathCheckResult {
		const auto target = TreeTarget::Parse(path, label, validation_root);
		if (!target) {
			return target.error();
		}

		ScopedFd current(
		    syscalls::Openat({.directory_fd = AT_FDCWD, .path = target->Root().c_str()},
			                 O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
		if (!current.Valid()) {
			return IoFailure("Failed to open directory root: " + target->Root().string(), errno);
		}
		struct stat root_stat{};
		if (syscalls::Fstat(current.Get(), &root_stat) != 0) {
			return IoFailure("Failed to stat directory root: " + target->Root().string(), errno);
		}
		if (auto root_security = CheckSecurePathStat(root_stat, SecurePathKind::kDirectory,
		                                             target->Root(), label, owner_uid);
		    !root_security.ok) {
			return root_security;
		}

		const TreePolicy policy{.label = label, .owner_uid = owner_uid};
		auto             current_path = target->Root();
		for (const auto &component : target->Relative()) {
			current_path /= component;
			const mode_t mode   = current_path == target->Leaf() ? leaf_mode : ancestor_mode;
			auto [status, next] = EnterSecureDirectoryComponent(
			    {
			        .parent         = &current,
			        .component      = &component,
			        .component_path = &current_path,
			        .mode           = mode,
			    },
			    policy);
			if (!status.ok) {
				return status;
			}
			current = std::move(next);
		}
		return {.ok = true};
	}

	auto CheckSecureRootOwnedFileParent(const std::filesystem::path &path, SecurePathLabels labels,
	                                    std::optional<uid_t>  owner_uid,
	                                    const ValidationRoot &validation_root)
	    -> SecurePathCheckResult {
		const auto target =
		    TreeTarget::Parse(path, labels.file, validation_root, TreeTargetKind::kFile);
		if (!target) {
			return target.error();
		}
		return CheckTreeTarget(*target, labels.directory, owner_uid);
	}

	auto CheckSecureRootOwnedFileWithDirectory(const std::filesystem::path &path,
	                                           SecurePathLabels             labels,
	                                           std::optional<uid_t>         owner_uid,
	                                           const ValidationRoot        &validation_root)
	    -> SecurePathCheckResult {
		const auto target =
		    TreeTarget::Parse(path, labels.file, validation_root, TreeTargetKind::kFile);
		if (!target) {
			return target.error();
		}
		if (auto directory_security = CheckTreeTarget(*target, labels.directory, owner_uid);
		    !directory_security.ok) {
			return directory_security;
		}
		return CheckValidatedPath(target->Leaf(), SecurePathKind::kRegularFile, labels.file,
		                          owner_uid);
	}

	auto CheckSecureRootOwnedFdWithDirectory(int fd, const std::filesystem::path &path,
	                                         SecurePathLabels      labels,
	                                         std::optional<uid_t>  owner_uid,
	                                         const ValidationRoot &validation_root)
	    -> SecurePathCheckResult {
		if (auto directory_security =
		        CheckSecureRootOwnedFileParent(path, labels, owner_uid, validation_root);
		    !directory_security.ok) {
			return directory_security;
		}
		return CheckSecureRootOwnedFd(fd, path, labels.file, owner_uid);
	}

}  // namespace howdy::native
