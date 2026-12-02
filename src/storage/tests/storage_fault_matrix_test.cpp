#include "base/face_metric.hpp"
#include "storage/user_model_store.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "storage_test/user_models_test_support.hpp"
#include "storage_testing/user_model_store_faults.hpp"
#include "support/syscall.hpp"
#include "support_testing/syscall_faults.hpp"
#include "test_support.hpp"
#include "validated_test_values.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

	namespace fs = std::filesystem;
	using howdy::native::NewUserModelEntry;
	using howdy::native::Syscall;
	using howdy::native::UserModelEntry;
	using howdy::native::UserModelMutationResult;
	using howdy::native::UserModelStatus;
	using howdy::native::UserModelStore;
	using howdy::native::support_testing::ErrnoFault;
	using howdy::native::support_testing::Fault;
	using howdy::native::support_testing::ScopedSyscallFaults;
	using howdy::native::user_model_store_testing::Hooks;
	using howdy::test::Expect;
	using howdy::test::ReadFile;
	using howdy::test::WriteFile;
	using howdy::test::user_models::MakeTestStoreConfig;
	using howdy::test::user_models::RequireSnapshot;
	using howdy::test::user_models::StagedUserModelPaths;

	constexpr auto kUser               = "alice";
	constexpr auto kBackend            = "opencv_dnn_sface";
	constexpr auto kModel              = "sface";
	constexpr auto kReplacementContent = "independent replacement";

	enum class Operation : std::uint8_t {
		kOutsideRoot,
		kDamaged,
		kStale,
		kFirst,
		kAppend,
		kClear,
	};

	enum class HookKind : std::uint8_t {
		kNone,
		kBeforeLock,
		kAfterLock,
		kStagingSwap,
		kBeforeCommit,
		kIdentitySwap,
		kRollbackExchange,
		kBeforeDelete,
		kWriteFailure,
		kSyncStage,
		kParentSync,
		kCleanup,
		kUnlink,
		kExchange,
		kCreateUnsupported,
	};

	enum class Destination : std::uint8_t {
		kOld,
		kSymlink,
		kAppended,
		kMissing,
		kReplacement,
	};

	struct MatrixRow {
		std::string_view     label;
		Operation            operation    = Operation::kAppend;
		HookKind             hook         = HookKind::kNone;
		std::optional<Fault> fault        = std::nullopt;
		UserModelStatus      status       = UserModelStatus::kOk;
		Destination          destination  = Destination::kOld;
		std::size_t          staged_files = 0;
	};

	auto MakeCases() -> std::array<MatrixRow, 32> {
		using enum Destination;
		using enum HookKind;
		using enum Operation;
		using enum Syscall;
		using enum UserModelStatus;
		return std::to_array<MatrixRow>({
		    {.label = "outside-root", .operation = kOutsideRoot, .status = kInsecurePath},
		    {.label = "damaged", .operation = kDamaged, .status = kParseError},
		    {.label = "stale", .operation = kStale, .status = kModelChanged},
		    {
		        .label       = "append before-lock",
		        .hook        = kBeforeLock,
		        .status      = kInsecurePath,
		        .destination = kSymlink,
		    },
		    {
		        .label       = "append after-lock",
		        .hook        = kAfterLock,
		        .status      = kInsecurePath,
		        .destination = kSymlink,
		    },
		    {
		        .label       = "append staging-swap",
		        .hook        = kStagingSwap,
		        .status      = kModelChanged,
		        .destination = kSymlink,
		    },
		    {
		        .label  = "append mkostemp#1 ENOSPC",
		        .fault  = Fault{.call = kMkostemp, .nth = 1, .kind = ErrnoFault{ENOSPC}},
		        .status = kWriteFailed,
		    },
		    {.label = "first ok", .operation = kFirst, .status = kOk, .destination = kAppended},
		    {
		        .label       = "first create-unsupported",
		        .operation   = kFirst,
		        .hook        = kCreateUnsupported,
		        .status      = kAtomicExchangeUnsupported,
		        .destination = kMissing,
		    },
		    {
		        .label       = "first fsync#2 EIO",
		        .operation   = kFirst,
		        .fault       = Fault{.call = kFsync, .nth = 2, .kind = ErrnoFault{EIO}},
		        .status      = kWriteFailed,
		        .destination = kMissing,
		    },
		    {
		        .label       = "first fsync#3 EIO",
		        .operation   = kFirst,
		        .fault       = Fault{.call = kFsync, .nth = 3, .kind = ErrnoFault{EIO}},
		        .status      = kDurabilityUncertain,
		        .destination = kAppended,
		    },
		    {.label = "append write", .hook = kWriteFailure, .status = kWriteFailed},
		    {.label = "append sync-stage", .hook = kSyncStage, .status = kWriteFailed},
		    {
		        .label       = "append before-commit",
		        .hook        = kBeforeCommit,
		        .status      = kModelChanged,
		        .destination = kReplacement,
		    },
		    {
		        .label  = "append write#1 ENOSPC",
		        .fault  = Fault{.call = kWrite, .nth = 1, .kind = ErrnoFault{ENOSPC}},
		        .status = kWriteFailed,
		    },
		    {
		        .label  = "append write#1 EDQUOT",
		        .fault  = Fault{.call = kWrite, .nth = 1, .kind = ErrnoFault{EDQUOT}},
		        .status = kWriteFailed,
		    },
		    {
		        .label  = "append fsync#1 EIO",
		        .fault  = Fault{.call = kFsync, .nth = 1, .kind = ErrnoFault{EIO}},
		        .status = kWriteFailed,
		    },
		    {.label = "append exchange", .hook = kExchange, .status = kAtomicExchangeUnsupported},
		    {
		        .label  = "append renameat2#1 EIO",
		        .fault  = Fault{.call = kRenameat2, .nth = 1, .kind = ErrnoFault{EIO}},
		        .status = kWriteFailed,
		    },
		    {
		        .label       = "append identity-swap",
		        .hook        = kIdentitySwap,
		        .status      = kModelChanged,
		        .destination = kReplacement,
		    },
		    {
		        .label        = "append rollback-exchange",
		        .hook         = kRollbackExchange,
		        .status       = kCommitStateUncertain,
		        .destination  = kAppended,
		        .staged_files = 1,
		    },
		    {
		        .label        = "append identity-swap fsync#2 EIO",
		        .hook         = kIdentitySwap,
		        .fault        = Fault{.call = kFsync, .nth = 2, .kind = ErrnoFault{EIO}},
		        .status       = kCommitStateUncertain,
		        .destination  = kReplacement,
		        .staged_files = 1,
		    },
		    {
		        .label        = "append cleanup",
		        .hook         = kCleanup,
		        .status       = kOk,
		        .destination  = kAppended,
		        .staged_files = 1,
		    },
		    {
		        .label       = "append parent-sync",
		        .hook        = kParentSync,
		        .status      = kDurabilityUncertain,
		        .destination = kAppended,
		    },
		    {
		        .label       = "append fsync#2 EIO",
		        .fault       = Fault{.call = kFsync, .nth = 2, .kind = ErrnoFault{EIO}},
		        .status      = kDurabilityUncertain,
		        .destination = kAppended,
		    },
		    {
		        .label       = "clear before-delete",
		        .operation   = kClear,
		        .hook        = kBeforeDelete,
		        .status      = kModelChanged,
		        .destination = kReplacement,
		    },
		    {
		        .label     = "clear unlink",
		        .operation = kClear,
		        .hook      = kUnlink,
		        .status    = kDeleteFailed,
		    },
		    {
		        .label        = "clear unlink renameat2#2 EIO",
		        .operation    = kClear,
		        .hook         = kUnlink,
		        .fault        = Fault{.call = kRenameat2, .nth = 2, .kind = ErrnoFault{EIO}},
		        .status       = kCommitStateUncertain,
		        .destination  = kMissing,
		        .staged_files = 1,
		    },
		    {
		        .label     = "clear unlink fsync#1 EIO",
		        .operation = kClear,
		        .hook      = kUnlink,
		        .fault     = Fault{.call = kFsync, .nth = 1, .kind = ErrnoFault{EIO}},
		        .status    = kCommitStateUncertain,
		    },
		    {
		        .label     = "clear renameat2#1 EIO",
		        .operation = kClear,
		        .fault     = Fault{.call = kRenameat2, .nth = 1, .kind = ErrnoFault{EIO}},
		        .status    = kDeleteFailed,
		    },
		    {
		        .label       = "clear fsync#1 EIO",
		        .operation   = kClear,
		        .fault       = Fault{.call = kFsync, .nth = 1, .kind = ErrnoFault{EIO}},
		        .status      = kDurabilityUncertain,
		        .destination = kMissing,
		    },
		    {.label = "clear ok", .operation = kClear, .status = kOk, .destination = kMissing},
		});
	}

	auto Entry(std::string label) -> NewUserModelEntry {
		return NewUserModelEntry{
		    .label     = std::move(label),
		    .backend   = kBackend,
		    .metric    = howdy::native::FaceMetric::kCosine,
		    .model     = kModel,
		    .encodings = {{0.1F, 0.2F}},
		};
	}

	auto PrepareHooks(HookKind kind, const fs::path &root) -> Hooks {
		Hooks      hooks;
		const auto replace = [other = root / "replacement"](const fs::path &path) -> void {
			fs::rename(other, path);
		};
		const auto swap_symlink = [other = root / "replacement"](const fs::path &path) -> void {
			fs::remove(path);
			fs::create_symlink(other, path);
		};
		switch (kind) {
			case HookKind::kNone:
				break;
			case HookKind::kBeforeLock:
				hooks.before_lock = swap_symlink;
				break;
			case HookKind::kAfterLock:
				hooks.after_lock_before_revalidate = swap_symlink;
				break;
			case HookKind::kStagingSwap:
				hooks.before_write_staging = swap_symlink;
				break;
			case HookKind::kBeforeCommit:
				hooks.before_write_commit = replace;
				break;
			case HookKind::kIdentitySwap:
				hooks.after_write_identity_check = replace;
				break;
			case HookKind::kRollbackExchange:
				hooks.after_write_identity_check = replace;
				hooks.rollback_exchange_errno    = EIO;
				break;
			case HookKind::kBeforeDelete:
				hooks.before_delete_commit = replace;
				break;
			case HookKind::kWriteFailure:
				hooks.fail_write = true;
				break;
			case HookKind::kSyncStage:
				hooks.fail_fsync = true;
				break;
			case HookKind::kParentSync:
				hooks.fail_parent_sync = true;
				break;
			case HookKind::kCleanup:
				hooks.fail_write_cleanup = true;
				break;
			case HookKind::kUnlink:
				hooks.fail_delete_unlink = true;
				break;
			case HookKind::kExchange:
				hooks.exchange_errno = ENOSYS;
				break;
			case HookKind::kCreateUnsupported:
				hooks.create_errno = ENOSYS;
				break;
		}
		return hooks;
	}

	auto DestinationMatches(const fs::path &path, const MatrixRow &row,
	                        const UserModelStore &ordinary, std::string_view old) -> bool {
		const auto kind = fs::symlink_status(path).type();
		if (row.destination == Destination::kMissing) {
			return kind == fs::file_type::not_found;
		}
		if (row.destination == Destination::kSymlink) {
			const auto target = path.parent_path() / "replacement";
			return kind == fs::file_type::symlink && fs::read_symlink(path) == target &&
			       ReadFile(target) == kReplacementContent;
		}
		if (kind != fs::file_type::regular) {
			return false;
		}
		if (row.destination == Destination::kAppended) {
			constexpr std::array<std::string_view, 2> labels{"previous", "added in matrix"};
			const std::span<const std::string_view>   expected(labels);
			const auto                                entries =
			    ordinary.ListEntries(howdy::test::RequireModelUser(kUser), kBackend, kModel);
			return entries.status == UserModelStatus::kOk &&
			       std::ranges::equal(entries.entries,
			                          row.operation == Operation::kFirst ? expected.last(1)
			                                                             : expected,
			                          {}, &UserModelEntry::label);
		}
		const auto contents = ReadFile(path);
		if (row.destination == Destination::kReplacement) {
			return contents == kReplacementContent;
		}
		return row.destination == Destination::kOld && contents == old;
	}

	auto RunRow(const fs::path &root, const MatrixRow &row) -> bool {
		const auto path = root / "alice.dat";
		fs::remove_all(root);
		fs::create_directory(root);
		fs::permissions(root, fs::perms::owner_all);
		if (!Expect(WriteFile(root / "replacement", kReplacementContent), "prepare replacement")) {
			return false;
		}
		fs::permissions(root / "replacement", fs::perms::owner_read | fs::perms::owner_write);
		const auto           location = MakeTestStoreConfig(root, root);
		const UserModelStore ordinary(location);
		if (row.operation != Operation::kFirst &&
		    !Expect(ordinary.AppendEntry(howdy::test::RequireModelUser(kUser), Entry("previous"))
		                    .status == UserModelStatus::kOk,
		            "seed model for fault test")) {
			return false;
		}
		if (row.operation == Operation::kDamaged &&
		    !Expect(WriteFile(path, "broken"), "damage model")) {
			return false;
		}
		const auto old      = row.operation == Operation::kFirst ? std::string{} : ReadFile(path);
		const auto snapshot = RequireSnapshot(ordinary, kUser);

		auto test_location = location;
		if (row.operation == Operation::kOutsideRoot) {
			test_location.validation_root.path = root / "unrelated";
		}
		const auto test_store =
		    howdy::native::user_model_store_testing::MakeUserModelStoreWithFaults(
		        std::move(test_location), PrepareHooks(row.hook, root));
		std::vector<Fault> injected;
		if (row.fault.has_value()) {
			injected.push_back(*row.fault);
		}
		const auto              expected_faults = injected.size();
		UserModelMutationResult result;
		bool                    ok = true;
		{
			const ScopedSyscallFaults faults(std::move(injected));
			switch (row.operation) {
				case Operation::kClear:
					if (!snapshot) {
						return Expect(false, "snapshot for clear");
					}
					result = test_store.ClearEntriesIfUnchanged(
					    howdy::test::RequireModelUser(kUser), *snapshot);
					break;
				case Operation::kStale:
					result = test_store.ClearEntriesIfUnchanged(
					    howdy::test::RequireModelUser(kUser), {});
					break;
				case Operation::kAppend:
				case Operation::kFirst:
				case Operation::kOutsideRoot:
				case Operation::kDamaged:
					result = test_store.AppendEntry(howdy::test::RequireModelUser(kUser),
					                                Entry("added in matrix"));
					break;
			}
			ok &= Expect(faults.Fired() == expected_faults, row.label);
		}

		ok &= Expect(result.status == row.status,
		             std::string(row.label) + ": " + result.error_message);
		ok &= Expect(DestinationMatches(path, row, ordinary, old), row.label);
		ok &= Expect(StagedUserModelPaths(root).size() == row.staged_files, row.label);
		return ok;
	}

}  // namespace

auto main() -> int {
	const auto root = fs::absolute("storage-fault-matrix");
	bool       ok   = true;
	for (const auto &row : MakeCases()) {
		ok &= RunRow(root, row);
	}
	fs::remove_all(root);
	return ok ? 0 : 1;
}
