#include "support/atomic_files.hpp"

#include "base/absolute_path.hpp"
#include "base/bit_flags.hpp"
#include "base/path_component.hpp"
#include "support/eintr.hpp"
#include "support/fd_io.hpp"
#include "support/scoped_fd.hpp"
#include "syscalls/internal.hpp"

#include <cerrno>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>

#include <sys/stat.h>
#include <sys/types.h>

#include <linux/fs.h>

namespace howdy::native {

	namespace {

		auto AtomicPathAt(const std::filesystem::path &path) -> syscalls::PathAt {
			return {.directory_fd = AT_FDCWD, .path = path.c_str()};
		}

		auto AtomicParentPath(const std::filesystem::path &path) -> std::filesystem::path {
			auto parent = path.parent_path();
			if (parent.empty()) {
				parent = ".";
			}
			return parent;
		}

		auto ParseTempDirectory(std::string_view text) -> std::optional<AbsolutePath> {
			// POSIX TMPDIR values routinely end with '/' (e.g. "/tmp/"). Trim trailing separators
			// while keeping "/" itself, and let AbsolutePath::Parse reject relative or dot
			// segments.
			while (text.size() > 1 && text.ends_with('/')) {
				text.remove_suffix(1);
			}
			return AbsolutePath::Parse(text);
		}

	}  // namespace

	auto CreateTemporaryStagedFile(const PathComponent &prefix, std::optional<FileOwner> owner)
	    -> std::optional<TemporaryStagedFile> {
		std::error_code error;
		const auto      temporary = std::filesystem::temp_directory_path(error);
		const auto      directory = error ? std::nullopt : ParseTempDirectory(temporary.native());
		if (!directory) {
			return std::nullopt;
		}
		const auto pattern = (directory->Path() / (std::string(prefix.View()) + "XXXXXX")).native();
		std::vector<char> writable(pattern.begin(), pattern.end());
		writable.push_back('\0');
		ScopedFd file(syscalls::Mkostemp(writable.data(), O_CLOEXEC));
		if (!file.Valid()) {
			return std::nullopt;
		}
		StagedFile staged(std::move(file), std::filesystem::path(writable.data()));
		if (syscalls::Fchmod(staged.Fd().Get(), S_IRUSR | S_IWUSR) != 0 ||
		    (owner && syscalls::Fchown(staged.Fd().Get(), owner->user, owner->group) != 0)) {
			return std::nullopt;
		}
		auto path = AbsolutePath::Parse(staged.Path().native());
		if (!path) {
			return std::nullopt;
		}
		return TemporaryStagedFile{
		    .staged = std::move(staged),
		    .path   = std::move(*path),
		};
	}

	void StagedFile::Cleanup() noexcept {
		fd_.Reset();
		if (!path_.empty()) {
			(void)syscalls::Unlinkat(AtomicPathAt(path_), 0);
			path_.clear();
		}
	}

	auto UnlinkFile(const AbsolutePath &path) -> std::expected<void, int> {
		if (syscalls::Unlinkat(AtomicPathAt(path.Path()), 0) != 0) {
			return std::unexpected(errno);
		}
		return {};
	}

	auto ReplacePath(const RenamePaths &paths) -> bool {
		return RetryOnEintr([&] -> int {
			       return syscalls::Renameat(AtomicPathAt(paths.from), AtomicPathAt(paths.to));
		       }) == 0;
	}

	auto AtomicRenameResultForErrno(int error_number) -> AtomicRenameResult {
		if (error_number == EEXIST) {
			return AtomicRenameResult::kDestinationExists;
		}
		if (error_number == ENOSYS || error_number == EINVAL || error_number == EOPNOTSUPP) {
			return AtomicRenameResult::kUnsupported;
		}
#ifdef ENOTSUP
		if (error_number == ENOTSUP) {
			return AtomicRenameResult::kUnsupported;
		}
#endif
		return AtomicRenameResult::kFailed;
	}

	auto AtomicRename(const RenamePaths &paths, AtomicRenameMode mode) -> AtomicRenameResult {
#if defined(RENAME_EXCHANGE) && defined(RENAME_NOREPLACE)
		const unsigned int flags =
		    mode == AtomicRenameMode::kExchange ? RENAME_EXCHANGE : RENAME_NOREPLACE;
		if (RetryOnEintr([&] -> int {
			    return syscalls::Renameat2(AtomicPathAt(paths.from), AtomicPathAt(paths.to), flags);
		    }) != 0) {
			return AtomicRenameResultForErrno(errno);
		}
		return AtomicRenameResult::kSuccess;
#else
		(void)paths;
		(void)mode;
		errno = ENOSYS;
		return AtomicRenameResult::kUnsupported;
#endif
	}

	auto SyncParentDirectory(const std::filesystem::path &path) -> bool {
		const auto parent = AtomicParentPath(path);
		ScopedFd dir_fd(syscalls::Openat(AtomicPathAt(parent), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
		if (dir_fd.Get() < 0) {
			return false;
		}

		if (!SyncFd(dir_fd.Get())) {
			return false;
		}
		return dir_fd.Close();
	}

	auto PrepareStagedFile(const std::filesystem::path &destination, std::string_view temp_prefix,
	                       mode_t default_mode, StagedFileMetadataPolicy metadata_policy,
	                       StagedFileParentPolicy parent_policy) -> std::optional<StagedFile> {
		const auto parent = AtomicParentPath(destination);
		if (parent_policy == StagedFileParentPolicy::kRequireExisting) {
			ScopedFd const parent_fd(syscalls::Openat(
			    AtomicPathAt(parent), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
			if (parent_fd.Get() < 0) {
				return std::nullopt;
			}
		} else {
			std::error_code create_ec;
			std::filesystem::create_directories(parent, create_ec);
			if (create_ec) {
				return std::nullopt;
			}
		}

		struct stat current_stat{};
		const bool  have_current_stat =
		    syscalls::Fstatat(AtomicPathAt(destination), &current_stat, AT_SYMLINK_NOFOLLOW) == 0;
		if (!have_current_stat && errno != ENOENT) {
			return std::nullopt;
		}
		if (have_current_stat && !S_ISREG(current_stat.st_mode)) {
			return std::nullopt;
		}

		std::string       temp_template = (parent / (std::string(temp_prefix) + "XXXXXX")).string();
		std::vector<char> writable(temp_template.begin(), temp_template.end());
		writable.push_back('\0');

		ScopedFd fd(syscalls::Mkostemp(writable.data(), O_CLOEXEC));
		if (fd.Get() < 0) {
			return std::nullopt;
		}

		StagedFile staged(std::move(fd), writable.data());
		if (have_current_stat && metadata_policy == StagedFileMetadataPolicy::kPreserveExisting) {
			if (syscalls::Fchown(staged.Fd().Get(), current_stat.st_uid, current_stat.st_gid) !=
			        0 ||
			    syscalls::Fchmod(staged.Fd().Get(),
			                     MaskedBitsAs<mode_t>(current_stat.st_mode, 07777)) != 0) {
				return std::nullopt;
			}
		} else if (syscalls::Fchmod(staged.Fd().Get(), default_mode) != 0) {
			return std::nullopt;
		}

		return staged;
	}

	auto WriteAtomicFile(const std::filesystem::path &path, std::string_view content,
	                     mode_t default_mode) -> AtomicFileCommitResult {
		auto staged = PrepareStagedFile(path, ".howdy-atomic-", default_mode);
		if (!staged.has_value()) {
			return AtomicFileCommitResult::kNotCommitted;
		}

		if (!WriteAllToFd(staged->Fd().Get(), content)) {
			return AtomicFileCommitResult::kNotCommitted;
		}

		return InstallStagedFile(*staged, path);
	}

}  // namespace howdy::native
