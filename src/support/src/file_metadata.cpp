#include "support/file_metadata.hpp"

#include "base/absolute_path.hpp"
#include "file_security/internal.hpp"
#include "support/file_security.hpp"
#include "support/scoped_fd.hpp"
#include "syscalls/internal.hpp"

#include <cerrno>
#include <expected>
#include <filesystem>
#include <optional>
#include <string_view>

#include <fcntl.h>

#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::native {

	class FileMetadataReader {
	public:
		[[nodiscard]] static auto Read(const struct stat &status) noexcept -> FileMetadata {
			return FileMetadata({
			    .device = status.st_dev,
			    .inode  = status.st_ino,
			    .size   = status.st_size,
			    .owner  = status.st_uid,
			    .mode   = status.st_mode,
			    .links  = status.st_nlink,
			    .modified =
			        {
			            .seconds     = status.st_mtim.tv_sec,
			            .nanoseconds = status.st_mtim.tv_nsec,
			        },
			    .changed =
			        {
			            .seconds     = status.st_ctim.tv_sec,
			            .nanoseconds = status.st_ctim.tv_nsec,
			        },
			});
		}
	};

	auto InspectPathNoFollow(const AbsolutePath &path) -> std::expected<FileMetadata, int> {
		struct stat status{};
		if (syscalls::Fstatat({.directory_fd = AT_FDCWD, .path = path.Path().c_str()}, &status,
		                      AT_SYMLINK_NOFOLLOW) != 0) {
			return std::unexpected(errno);
		}
		return FileMetadataReader::Read(status);
	}

	auto InspectOpenFile(const ScopedFd &file) -> std::expected<FileMetadata, int> {
		struct stat status{};
		if (syscalls::Fstat(file.Get(), &status) != 0) {
			return std::unexpected(errno);
		}
		return FileMetadataReader::Read(status);
	}

	auto FileMetadata::Size() const noexcept -> off_t {
		return data_.size;
	}

	auto FileMetadata::IsRegular() const noexcept -> bool {
		return S_ISREG(data_.mode);
	}

	auto FileMetadata::Owner() const noexcept -> uid_t {
		return data_.owner;
	}

	auto FileMetadata::Device() const noexcept -> dev_t {
		return data_.device;
	}

	auto FileMetadata::Inode() const noexcept -> ino_t {
		return data_.inode;
	}

	auto FileMetadata::Modified() const noexcept -> FileTimestamp {
		return data_.modified;
	}

	auto FileMetadata::Changed() const noexcept -> FileTimestamp {
		return data_.changed;
	}

	auto FileMetadata::MatchesFile(const FileMetadata &other) const noexcept -> bool {
		return data_.device == other.data_.device && data_.inode == other.data_.inode;
	}

	auto FileMetadata::CheckRegularFile(const std::filesystem::path &display_path,
	                                    std::string_view label, std::optional<uid_t> owner) const
	    -> SecurePathCheckResult {
		struct stat status{};
		status.st_mode  = data_.mode;
		status.st_uid   = data_.owner;
		status.st_nlink = data_.links;
		return CheckSecurePathStat(status, SecurePathKind::kRegularFile, display_path, label,
		                           owner);
	}

}  // namespace howdy::native
