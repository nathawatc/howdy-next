#include "atomic_files/commit_states.hpp"
#include "base/state_trace.hpp"
#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"

#include <filesystem>
#include <utility>

namespace howdy::native::atomic_files_detail {

	namespace {

		auto RenameStagedFile(const RenamePaths &paths, AtomicFileInstallPolicy policy,
		                      const CommitOperations &operations) -> AtomicRenameResult {
			if (policy == AtomicFileInstallPolicy::kReplaceExisting) {
				return ReplacePath(paths) ? AtomicRenameResult::kSuccess
				                          : AtomicRenameResult::kFailed;
			}
			return operations.atomic_rename(paths, AtomicRenameMode::kNoReplace);
		}

		auto CurrentCommitTrace() noexcept -> StateTraceSink & {
			constinit static thread_local StateTraceSink trace;
			return trace;
		}

	}  // namespace

	void RecordCommitTransition(CommitState from, CommitState to) {
		RecordStateTransition(
		    CurrentCommitTrace(),
		    {.table = "commit", .from = CommitStateName(from), .to = CommitStateName(to)});
	}

	auto ExchangeCommitTrace(StateTraceSink sink) noexcept -> StateTraceSink {
		return std::exchange(CurrentCommitTrace(), sink);
	}

	auto CommitStagedFile(StagedFile &staged, const std::filesystem::path &destination,
	                      AtomicFileInstallPolicy install_policy,
	                      const CommitOperations &operations) -> AtomicFileCommitResult {
		if (staged.Path().empty() || !staged.Fd().Valid() || !SyncFd(staged.Fd().Get())) {
			staged.Cleanup();
			TraceCommit<kStaged, kAborted>();
			return AtomicFileCommitResult::kNotCommitted;
		}
		TraceCommit<kStaged, kFileSynced>();

		if (!staged.Fd().Close()) {
			staged.Cleanup();
			TraceCommit<kFileSynced, kAborted>();
			return AtomicFileCommitResult::kNotCommitted;
		}
		TraceCommit<kFileSynced, kFileClosed>();

		const auto result = RenameStagedFile({.from = staged.Path(), .to = destination},
		                                     install_policy, operations);
		if (result != AtomicRenameResult::kSuccess) {
			staged.Cleanup();
			TraceCommit<kFileClosed, kAborted>();
			return FailedAtomicRenameCommitResult(result);
		}
		staged.Disarm();
		TraceCommit<kFileClosed, kRenamed>();

		if (operations.sync_parent(destination)) {
			TraceCommit<kRenamed, kDurable>();
			return AtomicFileCommitResult::kCommitted;
		}
		TraceCommit<kRenamed, kDurabilityUncertain>();
		return AtomicFileCommitResult::kCommittedSyncFailed;
	}

}  // namespace howdy::native::atomic_files_detail
