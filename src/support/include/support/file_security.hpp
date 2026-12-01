#pragma once

#include "support/file_security/validation_root.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::native {

	enum class SecurePathKind : std::uint8_t {
		kRegularFile,
		kDirectory,
	};

	struct SecurePathCheckResult {
		bool        ok = false;
		std::string error_message;
		int         error_code = 0;
	};

	// Root when running as root, else no owner requirement.
	[[nodiscard]] auto DefaultSecureOwnerUid() -> std::optional<uid_t>;

	[[nodiscard]] auto SecurePathKindName(SecurePathKind kind) -> const char *;

	// The type, owner, no group/world write, and (for files) single-link rules every secure path
	// check applies to one stat.
	[[nodiscard]] auto CheckSecurePathStat(const struct stat &stat, SecurePathKind kind,
	                                       const std::filesystem::path &path,
	                                       std::string_view             label,
	                                       std::optional<uid_t> owner_uid = DefaultSecureOwnerUid())
	    -> SecurePathCheckResult;

	[[nodiscard]] auto CheckSecureFd(int fd, SecurePathKind kind, const std::filesystem::path &path,
	                                 std::string_view     label,
	                                 std::optional<uid_t> owner_uid = DefaultSecureOwnerUid())
	    -> SecurePathCheckResult;

	[[nodiscard]] auto
	CheckSecureRootOwnedFd(int fd, const std::filesystem::path &path, std::string_view label,
	                       std::optional<uid_t> owner_uid = DefaultSecureOwnerUid())
	    -> SecurePathCheckResult;

	// A descriptor received from another process carries no path to walk; its open flags are the
	// only sign of whether it can write or is an O_PATH handle that cannot be read.
	[[nodiscard]] auto CheckReadOnlyFd(int fd, const std::filesystem::path &path,
	                                   std::string_view label) -> SecurePathCheckResult;

	// lstat-based: a symlink at `path` is refused, never followed.
	[[nodiscard]] auto CheckSecurePath(const std::filesystem::path &path, SecurePathKind kind,
	                                   std::string_view     label,
	                                   std::optional<uid_t> owner_uid = DefaultSecureOwnerUid())
	    -> SecurePathCheckResult;

	[[nodiscard]] auto
	CheckSecureRootOwnedFile(const std::filesystem::path &path, std::string_view label,
	                         std::optional<uid_t> owner_uid = DefaultSecureOwnerUid())
	    -> SecurePathCheckResult;

	[[nodiscard]] auto
	CheckSecureRootOwnedDirectory(const std::filesystem::path &path, std::string_view label,
	                              std::optional<uid_t> owner_uid = DefaultSecureOwnerUid())
	    -> SecurePathCheckResult;

	// Checks every directory from `validation_root` (default /) down to `path`. `path` must be
	// absolute, NUL-free and '..'-free; it is refused, not normalized, otherwise.
	[[nodiscard]] auto CheckSecureRootOwnedDirectoryTree(
	    const std::filesystem::path &path, std::string_view label,
	    std::optional<uid_t>                          owner_uid       = DefaultSecureOwnerUid(),
	    const file_security_internal::ValidationRoot &validation_root = {})
	    -> SecurePathCheckResult;

	// Creates the missing directories down to `path` (the leaf with `leaf_mode`, others with
	// `ancestor_mode`), walking descriptors with O_NOFOLLOW and checking each directory it enters,
	// created or found. Accepts exactly the targets CheckSecureRootOwnedDirectoryTree accepts.
	[[nodiscard]] auto
	CreateSecureDirectoryTree(const std::filesystem::path &path, std::string_view label,
	                          mode_t leaf_mode, mode_t ancestor_mode = 0700,
	                          std::optional<uid_t> owner_uid = DefaultSecureOwnerUid(),
	                          const file_security_internal::ValidationRoot &validation_root = {})
	    -> SecurePathCheckResult;

	struct SecurePathLabels {
		std::string_view directory;
		std::string_view file;
	};

	// Vets a file path and its parent tree without touching the file, for callers that open or
	// stage the file themselves.
	[[nodiscard]] auto CheckSecureRootOwnedFileParent(
	    const std::filesystem::path &path, SecurePathLabels labels,
	    std::optional<uid_t>                          owner_uid       = DefaultSecureOwnerUid(),
	    const file_security_internal::ValidationRoot &validation_root = {})
	    -> SecurePathCheckResult;

	[[nodiscard]] auto CheckSecureRootOwnedFileWithDirectory(
	    const std::filesystem::path &path, SecurePathLabels labels,
	    std::optional<uid_t>                          owner_uid       = DefaultSecureOwnerUid(),
	    const file_security_internal::ValidationRoot &validation_root = {})
	    -> SecurePathCheckResult;

	[[nodiscard]] auto CheckSecureRootOwnedFdWithDirectory(
	    int fd, const std::filesystem::path &path, SecurePathLabels labels,
	    std::optional<uid_t>                          owner_uid       = DefaultSecureOwnerUid(),
	    const file_security_internal::ValidationRoot &validation_root = {})
	    -> SecurePathCheckResult;

}  // namespace howdy::native
