#include "base/state_table.hpp"
#include "config/config_utils.hpp"
#include "config_path_test_support.hpp"
#include "config_test/config_utils_test_support.hpp"
#include "config_testing/config_write_trace.hpp"
#include "config_utils/config_write_states.hpp"
#include "state_trace_test.hpp"
#include "support/syscall.hpp"
#include "support_testing/syscall_faults.hpp"
#include "test_support.hpp"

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
	namespace detail = howdy::native::config_utils_internal;
	using howdy::native::ConfigWriteStatus;
	using howdy::native::Syscall;
	using howdy::native::support_testing::ErrnoFault;
	using howdy::native::support_testing::Fault;
	using howdy::native::support_testing::ScopedSyscallFaults;
	using howdy::native::support_testing::ShortTransfer;
	using howdy::test::Expect;

	constexpr auto kOld = "[core]\ndisabled = false\n";
	constexpr auto kNew = "[core]\ndisabled = true\n";

	struct MatrixRow {
		std::string scenario;
		std::string syscall;
		int         occurrence = 0;
		std::string fault;
		std::string expected;
		std::string destination;
	};

	auto FaultFor(const MatrixRow &row) -> std::optional<Fault> {
		const auto *const call =
		    std::ranges::find_if(howdy::native::kAllSyscalls, [&](Syscall code) -> bool {
			    return SyscallName(code) == row.syscall;
		    });
		if (call == howdy::native::kAllSyscalls.end() || row.occurrence < 1) {
			return std::nullopt;
		}
		if (row.fault == "short") {
			return Fault{.call = *call, .nth = row.occurrence, .kind = ShortTransfer{1}};
		}
		constexpr auto errors = std::to_array<std::pair<std::string_view, int>>({
		    {"EIO", EIO},
		    {"ENOSPC", ENOSPC},
		    {"EDQUOT", EDQUOT},
		    {"EINTR", EINTR},
		    {"EACCES", EACCES},
		});
		for (const auto &[label, code] : errors) {
			if (label == row.fault) {
				return Fault{.call = *call, .nth = row.occurrence, .kind = ErrnoFault{code}};
			}
		}
		return std::nullopt;
	}

	auto ExpectedTerminal(std::string_view status) -> std::string_view {
		if (status == "ok") {
			return "Durable";
		}
		if (status == "durability-uncertain") {
			return "DurabilityUncertain";
		}
		if (status == "install-failed") {
			return "Aborted";
		}
		return "Refused";
	}

	auto ValidRow(const MatrixRow &row) -> bool {
		constexpr std::array<std::string_view, 8> scenarios{
		    "blank",    "lock",    "lock-symlink", "stale",
		    "expected", "replace", "update",       "write-cleanup",
		};
		return std::ranges::find(scenarios, row.scenario) != scenarios.end() &&
		       (row.destination == "old" || row.destination == "new") &&
		       (row.syscall != "none" || (row.fault == "none" && row.occurrence == 0));
	}

	auto RunRow(const fs::path &root, const MatrixRow &row) -> bool {
		using howdy::native::ConfigReplaceOptions;
		using howdy::native::ConfigWriteResult;
		using enum ConfigWriteStatus;

		const auto path = root / "config.ini";
		fs::remove_all(root);
		fs::create_directory(root);
		fs::permissions(root, fs::perms::owner_all);
		if (!Expect(howdy::test::WriteConfigTestFile(path, kOld), "create config")) {
			return false;
		}
		auto config = ConfigReplaceOptions{
		    .lock            = row.scenario == "lock" || row.scenario == "lock-symlink" ||
			                   row.scenario == "expected" || row.scenario == "stale",
		    .validation_root = {.path = root},
		};
		const std::string expected = row.scenario == "stale" ? kNew : kOld;
		if (row.scenario == "stale" || row.scenario == "expected") {
			config.expected_current_content = &expected;
		}
		if (row.scenario == "lock-symlink") {
			fs::create_symlink(path, root / "config.ini.lock");
		}
		std::vector<Fault> injected;
		if (row.syscall != "none") {
			auto fault = FaultFor(row);
			if (!fault) {
				return Expect(false, "valid matrix fault");
			}
			injected.push_back(std::move(*fault));
		}
		const bool keep_stage = row.scenario == "write-cleanup";
		if (keep_stage) {
			injected.push_back({.call = Syscall::kUnlinkat, .kind = ErrnoFault{EIO}});
		}
		const auto                count = injected.size();
		const ScopedSyscallFaults faults(std::move(injected));
		const auto                result = [&] -> ConfigWriteResult {
			if (row.scenario == "update") {
				return howdy::test::config_input::UpdateConfigValue(
				    path, {.key = "disabled", .value = "true"},
				    {.validation_root = {.path = root}});
			}
			return howdy::test::config_input::ReplaceConfigContentAtomically(
			    path, row.scenario == "blank" ? "" : kNew, config);
		}();

		constexpr auto statuses = std::to_array<std::pair<std::string_view, ConfigWriteStatus>>({
		    {"ok", kOk},
		    {"invalid", kInvalidConfig},
		    {"lock-failed", kLockFailed},
		    {"stale", kStale},
		    {"read-failed", kReadFailed},
		    {"stage-failed", kStagingFailed},
		    {"install-failed", kInstallFailed},
		    {"durability-uncertain", kDurabilityUncertain},
		});
		bool           ok       = Expect(faults.Fired() == count, row.syscall);
		ok &= Expect(std::ranges::any_of(statuses,
		                                 [&](const auto &status) -> bool {
			                                 return status.first == row.expected &&
											        status.second == result.status;
		                                 }),
		             row.scenario + " " + row.syscall + " " + row.expected + " " + result.message);
		ok &= Expect(howdy::test::ReadFile(path) == (row.destination == "old" ? kOld : kNew),
		             "config on disk matches commit status");
		ok &= Expect(howdy::test::CountFilesWithPrefix(root, ".howdy-config-") ==
		                 static_cast<std::size_t>(keep_stage),
		             "staging files removed unless the injected unlink fails");
		return ok;
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	if (argc == 1) {
		std::cout << howdy::native::RenderMermaid(detail::kConfigWriteStates,
		                                          detail::ConfigWriteStateName);
		return 0;
	}
	if (argc != 3) {
		return 1;
	}
	const auto                 args = std::span(argv, static_cast<std::size_t>(argc));
	const auto                 root = fs::absolute("config-fault-matrix");
	std::ifstream              matrix(args.subspan(1).front());
	howdy::test::StateEvidence evidence;
	const howdy::native::config_testing::ScopedConfigWriteTrace trace(evidence.Sink());
	bool        ok = Expect(matrix.good(), "open config fault matrix");
	std::string line;
	while (std::getline(matrix, line)) {
		if (line.empty() || line.starts_with('#')) {
			continue;
		}
		std::istringstream fields(line);
		MatrixRow          row;
		std::string        extra;
		if (!(fields >> row.scenario >> row.syscall >> row.occurrence >> row.fault >>
		      row.expected >> row.destination) ||
		    (fields >> extra) || !ValidRow(row)) {
			return 1;
		}
		ok &= RunRow(root, row);
		ok &= evidence.CheckRun(detail::kConfigWriteStates, detail::ConfigWriteStateName,
		                        {
		                            .table    = "config_write",
		                            .entry    = "Begin",
		                            .terminal = ExpectedTerminal(row.expected),
		                            .label    = line,
		                        });
	}
	fs::remove_all(root);
	ok &= evidence.Finish(detail::kConfigWriteStates, detail::ConfigWriteStateName, args.back());
	return ok ? 0 : 1;
}
