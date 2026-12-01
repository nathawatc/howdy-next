#include "support/staged_file.hpp"

#include "atomic_files/commit_states.hpp"
#include "base/bit_flags.hpp"
#include "base/path_component.hpp"
#include "support/fd_io.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"
#include "syscalls/internal.hpp"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <expected>
#include <string>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

#include <sys/stat.h>

namespace howdy::native {

	namespace {

		auto StageName() -> std::string {
			static std::atomic<std::uint64_t> sequence{0};
			return ".howdy-stage-" + std::to_string(getpid()) + "-" +
			       std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
		}

		auto StagingSystemError() -> std::unexpected<SecureOpenError> {
			return std::unexpected(SecureOpenError{
			    .kind         = SecureOpenErrorKind::kSystem,
			    .error_number = errno,
			});
		}

	}  // namespace

	ValidatedStagedFile::ValidatedStagedFile(ScopedFd directory, ScopedFd staged, Names names,
	                                         Inode inode) noexcept
	    : directory_(std::move(directory))
	    , staged_(std::move(staged))
	    , names_(std::move(names))
	    , inode_(inode) {}

	ValidatedStagedFile::ValidatedStagedFile(ValidatedStagedFile &&other) noexcept
	    : directory_(std::move(other.directory_))
	    , staged_(std::move(other.staged_))
	    , names_(std::move(other.names_))
	    , inode_(other.inode_)
	    , pending_(std::exchange(other.pending_, false)) {}

	ValidatedStagedFile::~ValidatedStagedFile() {
		Cleanup();
	}

	auto ValidatedStagedFile::StillNamed() const noexcept -> bool {
		struct stat info{};
		return syscalls::Fstatat({.directory_fd = directory_.Get(), .path = names_.staged.CStr()},
		                         &info, AT_SYMLINK_NOFOLLOW) == 0 &&
		       info.st_dev == inode_.device && info.st_ino == inode_.number;
	}

	void ValidatedStagedFile::Cleanup() noexcept {
		if (pending_ && StillNamed()) {
			(void)syscalls::Unlinkat(
			    {.directory_fd = directory_.Get(), .path = names_.staged.CStr()}, 0);
		}
		pending_ = false;
		staged_.Reset();
	}

	auto ValidatedStagedFile::Commit() && -> CommitOutcome {
		using atomic_files_detail::TraceCommit;
		using enum atomic_files_detail::CommitState;
		if (!pending_ || !SyncFd(staged_.Get())) {
			Cleanup();
			TraceCommit<kStaged, kAborted>();
			return CommitOutcome::kFailed;
		}
		TraceCommit<kStaged, kFileSynced>();
		if (!StillNamed() || !staged_.Close()) {
			Cleanup();
			TraceCommit<kFileSynced, kAborted>();
			return CommitOutcome::kFailed;
		}
		TraceCommit<kFileSynced, kFileClosed>();
		const int dir = directory_.Get();
		if (syscalls::Renameat({.directory_fd = dir, .path = names_.staged.CStr()},
		                       {.directory_fd = dir, .path = names_.destination.CStr()}) != 0) {
			Cleanup();
			TraceCommit<kFileClosed, kAborted>();
			return CommitOutcome::kFailed;
		}
		pending_ = false;
		TraceCommit<kFileClosed, kRenamed>();
		if (SyncFd(dir)) {
			TraceCommit<kRenamed, kDurable>();
			return CommitOutcome::kDurable;
		}
		TraceCommit<kRenamed, kDurabilityUncertain>();
		return CommitOutcome::kMayHaveCommitted;
	}

	auto StageFile(const ValidatedDirFd &directory, PathComponent destination)
	    -> std::expected<ValidatedStagedFile, SecureOpenError> {
		ScopedFd dir(syscalls::DuplicateFdCloseOnExec(directory.Get()));
		if (!dir.Valid()) {
			return StagingSystemError();
		}

		constexpr int flags = CombineBitsAs<int>(O_RDWR, O_CREAT, O_EXCL, O_CLOEXEC, O_NOFOLLOW);
		for (int attempt = 0; attempt < 32; ++attempt) {
			auto name = PathComponent::Parse(StageName());
			if (!name || name->View() == destination.View()) {
				continue;
			}
			const syscalls::PathAt at{.directory_fd = dir.Get(), .path = name->CStr()};
			ScopedFd               staged(syscalls::Openat(at, flags, S_IRUSR | S_IWUSR));
			if (!staged.Valid()) {
				if (errno == EEXIST) {
					continue;
				}
				return StagingSystemError();
			}
			struct stat info{};
			if (syscalls::Fstat(staged.Get(), &info) != 0) {
				const auto error = StagingSystemError();
				(void)syscalls::Unlinkat(at, 0);
				return error;
			}
			return ValidatedStagedFile(
			    std::move(dir), std::move(staged),
			    {.staged = std::move(*name), .destination = std::move(destination)},
			    {.device = info.st_dev, .number = info.st_ino});
		}
		return std::unexpected(SecureOpenError{
		    .kind         = SecureOpenErrorKind::kSystem,
		    .error_number = EEXIST,
		});
	}

}  // namespace howdy::native
