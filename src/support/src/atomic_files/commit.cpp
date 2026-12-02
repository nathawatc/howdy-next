#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"

#include <filesystem>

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

	}  // namespace

	auto CommitStagedFile(StagedFile &staged, const std::filesystem::path &destination,
	                      AtomicFileInstallPolicy install_policy,
	                      const CommitOperations &operations) -> AtomicFileCommitResult {
		if (staged.Path().empty() || !staged.Fd().Valid() || !SyncFd(staged.Fd().Get())) {
			staged.Cleanup();
			return AtomicFileCommitResult::kNotCommitted;
		}

		if (!staged.Fd().Close()) {
			staged.Cleanup();
			return AtomicFileCommitResult::kNotCommitted;
		}

		const auto result = RenameStagedFile({.from = staged.Path(), .to = destination},
		                                     install_policy, operations);
		if (result != AtomicRenameResult::kSuccess) {
			staged.Cleanup();
			return FailedAtomicRenameCommitResult(result);
		}
		staged.Disarm();

		if (operations.sync_parent(destination)) {
			return AtomicFileCommitResult::kCommitted;
		}
		return AtomicFileCommitResult::kCommittedSyncFailed;
	}

}  // namespace howdy::native::atomic_files_detail
