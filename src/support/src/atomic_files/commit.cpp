#include "base/best_effort.hpp"
#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"

#include <cstdint>
#include <filesystem>

namespace howdy::native::atomic_files_detail {

	namespace {

		enum class RenameCallStatus : std::uint8_t {
			kCompleted,
			kThrew,
		};

		struct RenameAttempt {
			RenameCallStatus   status = RenameCallStatus::kCompleted;
			AtomicRenameResult result = AtomicRenameResult::kFailed;
		};

		auto RenameStagedFile(const RenamePaths &paths, AtomicFileInstallPolicy policy,
		                      const CommitOperations &operations) -> RenameAttempt {
			if (policy == AtomicFileInstallPolicy::kReplaceExisting) {
				return {
				    .status = RenameCallStatus::kCompleted,
				    .result = ReplacePath(paths) ? AtomicRenameResult::kSuccess
					                             : AtomicRenameResult::kFailed,
				};
			}
			if (!operations.atomic_rename) {
				return {
				    .status = RenameCallStatus::kCompleted,
				    .result = AtomicRenameResult::kFailed,
				};
			}
			auto       rename_result = AtomicRenameResult::kFailed;
			const auto call_status   = TryBestEffortNoexcept([&] -> void {
				rename_result = operations.atomic_rename(paths, AtomicRenameMode::kNoReplace);
			});
			if (call_status == BestEffortStatus::kThrew) {
				return {.status = RenameCallStatus::kThrew, .result = AtomicRenameResult::kFailed};
			}
			return {.status = RenameCallStatus::kCompleted, .result = rename_result};
		}

		auto SyncParentSafely(const std::filesystem::path &destination,
		                      const CommitOperations      &operations) -> bool {
			if (!operations.sync_parent) {
				return false;
			}
			bool       synced = false;
			const auto status = TryBestEffortNoexcept([&] -> void {
				synced = operations.sync_parent(destination);
			});
			return status == BestEffortStatus::kCompleted && synced;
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

		const auto attempt = RenameStagedFile({.from = staged.Path(), .to = destination},
		                                      install_policy, operations);
		if (attempt.status == RenameCallStatus::kThrew) {
			// Whether the callback completed the rename before throwing is unknown; remove any
			// remaining staging file and report uncertain commit state.
			staged.Cleanup();
			return AtomicFileCommitResult::kStateUncertain;
		}
		if (attempt.result != AtomicRenameResult::kSuccess) {
			staged.Cleanup();
			return FailedAtomicRenameCommitResult(attempt.result);
		}
		staged.Disarm();

		if (SyncParentSafely(destination, operations)) {
			return AtomicFileCommitResult::kCommitted;
		}
		return AtomicFileCommitResult::kCommittedSyncFailed;
	}

}  // namespace howdy::native::atomic_files_detail
