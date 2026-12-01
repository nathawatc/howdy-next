#include "base/face_metric.hpp"
#include "base/state_table.hpp"
#include "state_trace_test.hpp"
#include "storage/user_model_store.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "storage_test/user_models_test_support.hpp"
#include "storage_testing/transaction_trace.hpp"
#include "storage_testing/user_model_store_faults.hpp"
#include "support/syscall.hpp"
#include "support_testing/syscall_faults.hpp"
#include "test_support.hpp"
#include "user_model_store/transaction_states.hpp"
#include "validated_test_values.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

	namespace fs     = std::filesystem;
	namespace detail = howdy::native::user_model_store_internal;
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
	using howdy::native::user_model_store_testing::ScopedTransactionTrace;
	using howdy::test::Expect;
	using howdy::test::ReadFile;
	using howdy::test::StateEvidence;
	using howdy::test::WriteFile;
	using howdy::test::user_models::MakeTestStoreConfig;
	using howdy::test::user_models::RequireSnapshot;
	using howdy::test::user_models::StagedUserModelPaths;

	constexpr auto kUser        = "alice";
	constexpr auto kBackend     = "opencv_dnn_sface";
	constexpr auto kModel       = "sface";
	constexpr auto kReplacement = "independent replacement";

	struct MatrixRow {
		std::string operation;
		std::string hook;
		std::string syscall;
		int         occurrence = 0;
		std::string error;
		std::string status;
		std::string terminal;
		std::string destination;
		std::size_t staged_files = 0;
	};

	auto Entry(std::string label) -> NewUserModelEntry {
		return NewUserModelEntry{
		    .label     = std::move(label),
		    .backend   = kBackend,
		    .metric    = howdy::native::FaceMetric::kCosine,
		    .model     = kModel,
		    .encodings = {{0.1F, 0.2F}},
		};
	}

	auto PrepareHooks(std::string_view name, const fs::path &root) -> std::optional<Hooks> {
		Hooks      hooks;
		const auto replace = [other = root / "replacement"](const fs::path &path) -> void {
			fs::rename(other, path);
		};
		const auto swap_symlink = [other = root / "replacement"](const fs::path &path) -> void {
			fs::remove(path);
			fs::create_symlink(other, path);
		};
		if (name == "before-lock") {
			hooks.before_lock = swap_symlink;
		} else if (name == "after-lock") {
			hooks.after_lock_before_revalidate = swap_symlink;
		} else if (name == "staging-swap") {
			hooks.before_write_staging = swap_symlink;
		} else if (name == "before-commit") {
			hooks.before_write_commit = replace;
		} else if (name == "identity-swap" || name == "rollback-exchange") {
			hooks.after_write_identity_check = replace;
			if (name == "rollback-exchange") {
				hooks.rollback_exchange_errno = EIO;
			}
		} else if (name == "before-delete") {
			hooks.before_delete_commit = replace;
		} else if (name == "write") {
			hooks.fail_write = true;
		} else if (name == "sync-stage") {
			hooks.fail_fsync = true;
		} else if (name == "parent-sync") {
			hooks.fail_parent_sync = true;
		} else if (name == "cleanup") {
			hooks.fail_write_cleanup = true;
		} else if (name == "unlink") {
			hooks.fail_delete_unlink = true;
		} else if (name == "exchange") {
			hooks.exchange_errno = ENOSYS;
		} else if (name == "create-unsupported") {
			hooks.create_errno = ENOSYS;
		} else if (name != "none") {
			return std::nullopt;
		}
		return hooks;
	}

	auto FaultFor(const MatrixRow &row) -> std::optional<Fault> {
		const auto *const call =
		    std::ranges::find_if(howdy::native::kAllSyscalls, [&](Syscall code) -> bool {
			    return SyscallName(code) == row.syscall;
		    });
		constexpr auto    errors = std::to_array<std::pair<std::string_view, int>>({
		    {"EIO", EIO},
		    {"ENOSPC", ENOSPC},
		    {"EDQUOT", EDQUOT},
		});
		const auto *const code   = std::ranges::find_if(errors, [&](const auto &error) -> bool {
			return error.first == row.error;
		});
		if (call == howdy::native::kAllSyscalls.end() || code == errors.end() ||
		    row.occurrence < 1) {
			return std::nullopt;
		}
		return Fault{.call = *call, .nth = row.occurrence, .kind = ErrnoFault{code->second}};
	}

	auto DestinationMatches(const fs::path &path, const MatrixRow &row,
	                        const UserModelStore &ordinary, std::string_view old) -> bool {
		const auto kind = fs::symlink_status(path).type();
		if (row.destination == "missing") {
			return kind == fs::file_type::not_found;
		}
		if (row.destination == "symlink") {
			const auto target = path.parent_path() / "replacement";
			return kind == fs::file_type::symlink && fs::read_symlink(path) == target &&
			       ReadFile(target) == kReplacement;
		}
		if (kind != fs::file_type::regular) {
			return false;
		}
		if (row.destination == "appended") {
			constexpr std::array<std::string_view, 2> labels{"previous", "added in matrix"};
			const std::span<const std::string_view>   expected(labels);
			const auto                                entries =
			    ordinary.ListEntries(howdy::test::RequireModelUser(kUser), kBackend, kModel);
			return entries.status == UserModelStatus::kOk &&
			       std::ranges::equal(entries.entries,
			                          row.operation == "first" ? expected.last(1) : expected, {},
			                          &UserModelEntry::label);
		}
		const auto contents = ReadFile(path);
		if (row.destination == "replacement") {
			return contents == kReplacement;
		}
		return row.destination == "old" && contents == old;
	}

	auto CheckStatus(UserModelStatus actual, std::string_view expected) -> bool {
		using enum UserModelStatus;
		constexpr auto statuses = std::to_array<std::pair<std::string_view, UserModelStatus>>({
		    {"ok", kOk},
		    {"parse-error", kParseError},
		    {"changed", kModelChanged},
		    {"insecure", kInsecurePath},
		    {"write-failed", kWriteFailed},
		    {"unsupported", kAtomicExchangeUnsupported},
		    {"delete-failed", kDeleteFailed},
		    {"durability-uncertain", kDurabilityUncertain},
		    {"state-uncertain", kCommitStateUncertain},
		});
		return std::ranges::any_of(statuses, [&](const auto &status) -> bool {
			return status.first == expected && status.second == actual;
		});
	}

	auto RunRow(const fs::path &root, const MatrixRow &row, StateEvidence &evidence) -> bool {
		const auto path = root / "alice.dat";
		fs::remove_all(root);
		fs::create_directory(root);
		fs::permissions(root, fs::perms::owner_all);
		if (!Expect(WriteFile(root / "replacement", kReplacement), "prepare replacement")) {
			return false;
		}
		fs::permissions(root / "replacement", fs::perms::owner_read | fs::perms::owner_write);
		const auto           location = MakeTestStoreConfig(root, root);
		const UserModelStore ordinary(location);
		if (row.operation != "first" &&
		    !Expect(ordinary.AppendEntry(howdy::test::RequireModelUser(kUser), Entry("previous"))
		                    .status == UserModelStatus::kOk,
		            "seed model for fault test")) {
			return false;
		}
		if (row.operation == "damaged" && !Expect(WriteFile(path, "broken"), "damage model")) {
			return false;
		}
		const auto old      = row.operation == "first" ? std::string{} : ReadFile(path);
		const auto snapshot = RequireSnapshot(ordinary, kUser);

		auto hooks = PrepareHooks(row.hook, root);
		if (!hooks) {
			return Expect(false, row.hook);
		}
		auto test_location = location;
		if (row.operation == "outside-root") {
			test_location.validation_root.path = root / "unrelated";
		}
		const auto test_store =
		    howdy::native::user_model_store_testing::MakeUserModelStoreWithFaults(
		        std::move(test_location), std::move(*hooks));
		std::vector<Fault> injected;
		if (row.syscall != "none") {
			auto fault = FaultFor(row);
			if (!fault) {
				return Expect(false, row.syscall);
			}
			injected.push_back(std::move(*fault));
		} else if (row.occurrence != 0 || row.error != "none") {
			return Expect(false, "invalid empty fault");
		}
		const auto              expected_faults = injected.size();
		UserModelMutationResult result;
		bool                    ok = true;
		{
			const ScopedTransactionTrace trace(evidence.Sink());
			const ScopedSyscallFaults    faults(std::move(injected));
			if (row.operation == "clear" && snapshot) {
				result = test_store.ClearEntriesIfUnchanged(howdy::test::RequireModelUser(kUser),
				                                            *snapshot);
			} else if (row.operation == "stale") {
				result =
				    test_store.ClearEntriesIfUnchanged(howdy::test::RequireModelUser(kUser), {});
			} else if (row.operation == "append" || row.operation == "first" ||
			           row.operation == "outside-root" || row.operation == "damaged") {
				result = test_store.AppendEntry(howdy::test::RequireModelUser(kUser),
				                                Entry("added in matrix"));
			} else {
				return Expect(false, row.operation);
			}
			ok &= Expect(faults.Fired() == expected_faults, row.syscall);
		}

		ok &=
		    Expect(CheckStatus(result.status, row.status),
			       row.operation + " " + row.hook + " " + row.status + " " + result.error_message);
		ok &= Expect(DestinationMatches(path, row, ordinary, old), row.destination);
		ok &= Expect(StagedUserModelPaths(root).size() == row.staged_files, row.hook);
		return ok;
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	if (argc == 1) {
		std::cout << howdy::native::RenderMermaid(detail::kTransactionStates,
		                                          detail::TransactionStateName);
		return 0;
	}
	if (argc != 3) {
		return 1;
	}
	const auto    args = std::span(argv, static_cast<std::size_t>(argc));
	const auto    root = fs::absolute("storage-fault-matrix");
	std::ifstream matrix(args.subspan(1).front());
	StateEvidence evidence;
	bool          ok = Expect(matrix.good(), "open storage fault matrix");
	std::string   line;
	while (std::getline(matrix, line)) {
		if (line.empty() || line.starts_with('#')) {
			continue;
		}
		std::istringstream fields(line);
		MatrixRow          row;
		std::string        extra;
		if (!(fields >> row.operation >> row.hook >> row.syscall >> row.occurrence >> row.error >>
		      row.status >> row.terminal >> row.destination >> row.staged_files) ||
		    (fields >> extra)) {
			return 1;
		}
		ok &= RunRow(root, row, evidence);
		ok &= evidence.CheckRun(detail::kTransactionStates, detail::TransactionStateName,
		                        {
		                            .table    = "storage_transaction",
		                            .entry    = "Begin",
		                            .terminal = row.terminal,
		                            .label    = line,
		                        });
	}
	fs::remove_all(root);
	ok &= evidence.Finish(detail::kTransactionStates, detail::TransactionStateName, args.back());
	return ok ? 0 : 1;
}
