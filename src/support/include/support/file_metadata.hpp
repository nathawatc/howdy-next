#pragma once

#include "base/absolute_path.hpp"
#include "support/file_security.hpp"
#include "support/scoped_fd.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string_view>

#include <sys/types.h>

namespace howdy::native {

	class FileMetadata;

	[[nodiscard]] auto InspectPathNoFollow(const AbsolutePath &path)
	    -> std::expected<FileMetadata, int>;
	[[nodiscard]] auto InspectOpenFile(const ScopedFd &file) -> std::expected<FileMetadata, int>;

	struct FileTimestamp {
		std::int64_t seconds;
		std::int64_t nanoseconds;
	};

	class FileMetadata {
	public:
		[[nodiscard]] auto Size() const noexcept -> off_t;
		[[nodiscard]] auto IsRegular() const noexcept -> bool;
		[[nodiscard]] auto Owner() const noexcept -> uid_t;
		[[nodiscard]] auto Device() const noexcept -> dev_t;
		[[nodiscard]] auto Inode() const noexcept -> ino_t;
		[[nodiscard]] auto Modified() const noexcept -> FileTimestamp;
		[[nodiscard]] auto Changed() const noexcept -> FileTimestamp;
		[[nodiscard]] auto MatchesFile(const FileMetadata &other) const noexcept -> bool;
		[[nodiscard]] auto CheckRegularFile(const std::filesystem::path &display_path,
		                                    std::string_view             label,
		                                    std::optional<uid_t>         owner) const
		    -> SecurePathCheckResult;

	private:
		friend auto InspectPathNoFollow(const AbsolutePath &path)
		    -> std::expected<FileMetadata, int>;
		friend auto InspectOpenFile(const ScopedFd &file) -> std::expected<FileMetadata, int>;

		friend class FileMetadataReader;

		struct Data {
			dev_t         device;
			ino_t         inode;
			off_t         size;
			uid_t         owner;
			mode_t        mode;
			nlink_t       links;
			FileTimestamp modified;
			FileTimestamp changed;
		};

		explicit FileMetadata(Data data) noexcept
		    : data_(data) {}

		Data data_;
	};

}  // namespace howdy::native
