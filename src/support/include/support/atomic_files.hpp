#pragma once

#include "base/absolute_path.hpp"
#include "base/path_component.hpp"
#include "support/scoped_fd.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

#include <sys/types.h>

namespace howdy::native {

	inline constexpr mode_t kDefaultAtomicFileMode = 0644;

	class StagedFile {
	public:
		StagedFile() noexcept = default;

		StagedFile(ScopedFd staged_fd, std::filesystem::path staged_path) noexcept
		    : fd_(std::move(staged_fd))
		    , path_(std::move(staged_path)) {}

		StagedFile(const StagedFile &)                     = delete;
		auto operator=(const StagedFile &) -> StagedFile & = delete;

		StagedFile(StagedFile &&other) noexcept
		    : fd_(std::move(other.fd_))
		    , path_(std::move(other.path_)) {
			other.path_.clear();
		}

		auto operator=(StagedFile &&other) noexcept -> StagedFile & {
			if (this != &other) {
				Cleanup();
				fd_   = std::move(other.fd_);
				path_ = std::move(other.path_);
				other.path_.clear();
			}
			return *this;
		}

		// Only unlinks an uncommitted staging path; commit clears `path_` immediately after rename.
		~StagedFile() {
			Cleanup();
		}

		[[nodiscard]] auto Fd() noexcept -> ScopedFd & {
			return fd_;
		}

		[[nodiscard]] auto Fd() const noexcept -> const ScopedFd & {
			return fd_;
		}

		[[nodiscard]] auto Path() const noexcept -> const std::filesystem::path & {
			return path_;
		}

		void Disarm() noexcept {
			path_.clear();
		}

		// Closes the descriptor and unlinks the staging path if it was never committed.
		void Cleanup() noexcept;

	private:
		ScopedFd              fd_;
		std::filesystem::path path_;
	};

	struct FileOwner {
		uid_t user;
		gid_t group;
	};

	struct TemporaryStagedFile {
		StagedFile   staged;
		AbsolutePath path;
	};

	// An exclusive, close-on-exec editor copy in the process scratch directory.
	[[nodiscard]] auto CreateTemporaryStagedFile(const PathComponent     &prefix,
	                                             std::optional<FileOwner> owner)
	    -> std::optional<TemporaryStagedFile>;

	enum class StagedFileMetadataPolicy : std::uint8_t {
		kPreserveExisting,
		kUseDefaultMode,
	};

	enum class StagedFileParentPolicy : std::uint8_t {
		kCreate,
		kRequireExisting,
	};

	enum class AtomicFileInstallPolicy : std::uint8_t {
		kReplaceExisting,
		kNoReplaceExisting,
	};

	enum class AtomicFileCommitResult : std::uint8_t {
		kNotCommitted,
		// The kernel or filesystem lacks the renameat2 operation the commit needs.
		kAtomicRenameUnsupported,
		// A no-replace install found its destination taken.
		kDestinationExists,
		// The destination no longer names what the caller opened.
		kDestinationChanged,
		kCommitted,
		kCommittedSyncFailed,
		kStateUncertain,
	};

	[[nodiscard]] constexpr auto AtomicFileMayHaveCommitted(AtomicFileCommitResult result) -> bool {
		return result == AtomicFileCommitResult::kCommitted ||
		       result == AtomicFileCommitResult::kCommittedSyncFailed ||
		       result == AtomicFileCommitResult::kStateUncertain;
	}

	[[nodiscard]] constexpr auto AtomicFileCommitIsDurable(AtomicFileCommitResult result) -> bool {
		return result == AtomicFileCommitResult::kCommitted;
	}

	using SyncParentDirectoryFn = bool (*)(const std::filesystem::path &path);

	enum class AtomicRenameMode : std::uint8_t {
		// Swap two existing paths (RENAME_EXCHANGE).
		kExchange,
		// Link a new path in only if nothing is there yet (RENAME_NOREPLACE).
		kNoReplace,
	};

	enum class AtomicRenameResult : std::uint8_t {
		kSuccess,
		kFailed,
		kUnsupported,
		kDestinationExists,
	};

	[[nodiscard]] auto AtomicRenameResultForErrno(int error_number) -> AtomicRenameResult;

	// The two ends of a rename, named so a call site cannot swap them unnoticed.
	struct RenamePaths {
		std::filesystem::path from;
		std::filesystem::path to;
	};

	// renameat2 of `paths.from` onto `paths.to` in `mode`, retried on EINTR. kUnsupported when
	// the build, the kernel or the filesystem lacks the operation.
	[[nodiscard]] auto AtomicRename(const RenamePaths &paths, AtomicRenameMode mode)
	    -> AtomicRenameResult;

	// renameat(2) of `paths.from` over `paths.to`, retried on EINTR, replacing whatever is there.
	[[nodiscard]] auto ReplacePath(const RenamePaths &paths) -> bool;

	// Unlinks a directory entry without following it. Directories are refused.
	[[nodiscard]] auto UnlinkFile(const AbsolutePath &path) -> std::expected<void, int>;

	using AtomicRenameFn = AtomicRenameResult (*)(const RenamePaths &paths, AtomicRenameMode mode);

	// The commit result of a rename that did not succeed.
	[[nodiscard]] constexpr auto FailedAtomicRenameCommitResult(AtomicRenameResult result)
	    -> AtomicFileCommitResult {
		if (result == AtomicRenameResult::kUnsupported) {
			return AtomicFileCommitResult::kAtomicRenameUnsupported;
		}
		if (result == AtomicRenameResult::kDestinationExists) {
			return AtomicFileCommitResult::kDestinationExists;
		}
		return AtomicFileCommitResult::kNotCommitted;
	}

	// fsyncs the directory holding `path`, so a rename into it survives a crash.
	[[nodiscard]] auto SyncParentDirectory(const std::filesystem::path &path) -> bool;

	// Creates a staging file beside `destination` (mkostemp, O_CLOEXEC) carrying the existing
	// destination's owner and mode, or `default_mode` when there is none or the policy says so.
	// nullopt when the destination exists but is not a regular file, or any step fails.
	[[nodiscard]] auto PrepareStagedFile(
	    const std::filesystem::path &destination, std::string_view temp_prefix,
	    mode_t                   default_mode    = kDefaultAtomicFileMode,
	    StagedFileMetadataPolicy metadata_policy = StagedFileMetadataPolicy::kPreserveExisting,
	    StagedFileParentPolicy   parent_policy   = StagedFileParentPolicy::kCreate)
	    -> std::optional<StagedFile>;

	namespace atomic_files_detail {

		struct CommitOperations {
			std::function<bool(const std::filesystem::path &)>                       sync_parent;
			std::function<AtomicRenameResult(const RenamePaths &, AtomicRenameMode)> atomic_rename;
		};

		[[nodiscard]] auto
		CommitStagedFile(StagedFile &staged, const std::filesystem::path &destination,
		                 AtomicFileInstallPolicy install_policy, const CommitOperations &operations)
		    -> AtomicFileCommitResult;

	}  // namespace atomic_files_detail

	// On pre-rename failure, closes the descriptor and attempts to remove the staging file.
	//
	// `sync_parent` and `atomic_rename` may be function pointers or callables that carry their own
	// context, such as a store's test hooks. A null or empty `sync_parent` (nullptr, a null
	// function pointer, or an empty std::function) skips the sync and reports
	// kCommittedSyncFailed; a throwing `sync_parent` also reports kCommittedSyncFailed. A null or
	// empty `atomic_rename` under kNoReplaceExisting cleans up and reports kNotCommitted; a
	// throwing `atomic_rename` cleans up and reports kStateUncertain because whether the rename
	// occurred before the exception is unknown. Callables are tested through their decayed types,
	// so a plain function name is checked as a pointer rather than as an address that is never
	// null.
	template <typename SyncParent = SyncParentDirectoryFn, typename Rename = AtomicRenameFn>
	inline auto InstallStagedFile(
	    StagedFile &staged, const std::filesystem::path &destination,
	    const SyncParent       &sync_parent    = SyncParentDirectory,
	    AtomicFileInstallPolicy install_policy = AtomicFileInstallPolicy::kReplaceExisting,
	    Rename                  atomic_rename  = AtomicRename) -> AtomicFileCommitResult {
		const auto has_callable = []<typename Callable>(const Callable &callable) -> bool {
			using Decayed = std::decay_t<Callable>;
			if constexpr (std::is_null_pointer_v<Decayed>) {
				return false;
			} else if constexpr (std::is_constructible_v<bool, const Decayed &>) {
				const Decayed &decayed = callable;
				return static_cast<bool>(decayed);
			} else {
				return true;
			}
		};

		std::function<bool(const std::filesystem::path &)> sync;
		if (has_callable(sync_parent)) {
			sync = [&sync_parent](const std::filesystem::path &path) -> bool {
				if constexpr (!std::is_null_pointer_v<std::decay_t<SyncParent>>) {
					return sync_parent(path);
				}
				return false;
			};
		}

		std::function<AtomicRenameResult(const RenamePaths &, AtomicRenameMode)> rename;
		if (has_callable(atomic_rename)) {
			rename = [&atomic_rename](const RenamePaths &paths,
			                          AtomicRenameMode   mode) -> AtomicRenameResult {
				if constexpr (!std::is_null_pointer_v<std::decay_t<Rename>>) {
					return atomic_rename(paths, mode);
				}
				return AtomicRenameResult::kFailed;
			};
		}

		return atomic_files_detail::CommitStagedFile(staged, destination, install_policy,
		                                             {
		                                                 .sync_parent   = std::move(sync),
		                                                 .atomic_rename = std::move(rename),
		                                             });
	}

	// Stages `content` beside `path` and installs it over `path`.
	[[nodiscard]] auto WriteAtomicFile(const std::filesystem::path &path, std::string_view content,
	                                   mode_t default_mode = kDefaultAtomicFileMode)
	    -> AtomicFileCommitResult;

}  // namespace howdy::native
