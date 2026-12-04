#include "config/config_utils.hpp"
#include "config_path_test_support.hpp"
#include "config_test/config_utils_test_support.hpp"
#include "support/syscall.hpp"
#include "support_testing/syscall_faults.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

	namespace fs = std::filesystem;
	using howdy::native::ConfigWriteStatus;
	using howdy::native::Syscall;
	using howdy::native::support_testing::ErrnoFault;
	using howdy::native::support_testing::Fault;
	using howdy::native::support_testing::ScopedSyscallFaults;
	using howdy::native::support_testing::ShortTransfer;
	using howdy::test::Expect;

	constexpr auto kOldContent = "[core]\ndisabled = false\n";
	constexpr auto kNewContent = "[core]\ndisabled = true\n";

	enum class Scenario : std::uint8_t {
		kBlank,
		kLock,
		kLockSymlink,
		kStaleContent,
		kExpected,
		kReplace,
		kUpdate,
		kWriteCleanup,
	};

	enum class Destination : std::uint8_t {
		kOld,
		kNew,
	};

	struct MatrixRow {
		std::string_view     label;
		Scenario             scenario    = Scenario::kReplace;
		std::optional<Fault> fault       = std::nullopt;
		ConfigWriteStatus    expected    = ConfigWriteStatus::kOk;
		Destination          destination = Destination::kOld;
	};

	auto MakeCases() -> std::array<MatrixRow, 27> {
		using enum ConfigWriteStatus;
		using enum Destination;
		using enum Scenario;
		using enum Syscall;
		return std::to_array<MatrixRow>({
		    {.label = "blank", .scenario = kBlank, .expected = kInvalidConfig},
		    {.label = "lock-symlink", .scenario = kLockSymlink, .expected = kLockFailed},
		    {
		        .label    = "lock openat#1 EACCES",
		        .scenario = kLock,
		        .fault    = Fault{.call = kOpenat, .nth = 1, .kind = ErrnoFault{EACCES}},
		        .expected = kLockFailed,
		    },
		    {
		        .label    = "lock openat#2 EACCES",
		        .scenario = kLock,
		        .fault    = Fault{.call = kOpenat, .nth = 2, .kind = ErrnoFault{EACCES}},
		        .expected = kLockFailed,
		    },
		    {
		        .label    = "lock fcntl#1 EIO",
		        .scenario = kLock,
		        .fault    = Fault{.call = kFcntl, .nth = 1, .kind = ErrnoFault{EIO}},
		        .expected = kLockFailed,
		    },
		    {
		        .label    = "lock flock#1 EIO",
		        .scenario = kLock,
		        .fault    = Fault{.call = kFlock, .nth = 1, .kind = ErrnoFault{EIO}},
		        .expected = kLockFailed,
		    },
		    {
		        .label       = "lock flock#1 EINTR",
		        .scenario    = kLock,
		        .fault       = Fault{.call = kFlock, .nth = 1, .kind = ErrnoFault{EINTR}},
		        .expected    = kOk,
		        .destination = kNew,
		    },
		    {.label = "stale", .scenario = kStaleContent, .expected = kStale},
		    {
		        .label    = "expected pread#1 EIO",
		        .scenario = kExpected,
		        .fault    = Fault{.call = kPread, .nth = 1, .kind = ErrnoFault{EIO}},
		        .expected = kReadFailed,
		    },
		    {
		        .label    = "replace openat#1 EACCES",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kOpenat, .nth = 1, .kind = ErrnoFault{EACCES}},
		        .expected = kStagingFailed,
		    },
		    {
		        .label    = "replace mkostemp#1 ENOSPC",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kMkostemp, .nth = 1, .kind = ErrnoFault{ENOSPC}},
		        .expected = kStagingFailed,
		    },
		    {
		        .label    = "replace fstatat#5 EIO",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kFstatat, .nth = 5, .kind = ErrnoFault{EIO}},
		        .expected = kStagingFailed,
		    },
		    {
		        .label    = "replace fchown#1 EACCES",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kFchown, .nth = 1, .kind = ErrnoFault{EACCES}},
		        .expected = kStagingFailed,
		    },
		    {
		        .label    = "replace fchmod#1 EIO",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kFchmod, .nth = 1, .kind = ErrnoFault{EIO}},
		        .expected = kStagingFailed,
		    },
		    {
		        .label    = "replace write#1 ENOSPC",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kWrite, .nth = 1, .kind = ErrnoFault{ENOSPC}},
		        .expected = kInstallFailed,
		    },
		    {
		        .label    = "replace write#1 EDQUOT",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kWrite, .nth = 1, .kind = ErrnoFault{EDQUOT}},
		        .expected = kInstallFailed,
		    },
		    {
		        .label       = "replace write#1 EINTR",
		        .scenario    = kReplace,
		        .fault       = Fault{.call = kWrite, .nth = 1, .kind = ErrnoFault{EINTR}},
		        .expected    = kOk,
		        .destination = kNew,
		    },
		    {
		        .label       = "replace write#1 short",
		        .scenario    = kReplace,
		        .fault       = Fault{.call = kWrite, .nth = 1, .kind = ShortTransfer{1}},
		        .expected    = kOk,
		        .destination = kNew,
		    },
		    {
		        .label    = "replace fsync#1 EIO",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kFsync, .nth = 1, .kind = ErrnoFault{EIO}},
		        .expected = kInstallFailed,
		    },
		    {
		        .label    = "replace close#2 EIO",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kClose, .nth = 2, .kind = ErrnoFault{EIO}},
		        .expected = kInstallFailed,
		    },
		    {
		        .label    = "replace renameat#1 EIO",
		        .scenario = kReplace,
		        .fault    = Fault{.call = kRenameat, .nth = 1, .kind = ErrnoFault{EIO}},
		        .expected = kInstallFailed,
		    },
		    {
		        .label       = "replace fsync#2 EIO",
		        .scenario    = kReplace,
		        .fault       = Fault{.call = kFsync, .nth = 2, .kind = ErrnoFault{EIO}},
		        .expected    = kDurabilityUncertain,
		        .destination = kNew,
		    },
		    {
		        .label       = "replace openat#2 EACCES",
		        .scenario    = kReplace,
		        .fault       = Fault{.call = kOpenat, .nth = 2, .kind = ErrnoFault{EACCES}},
		        .expected    = kDurabilityUncertain,
		        .destination = kNew,
		    },
		    {
		        .label       = "replace close#3 EIO",
		        .scenario    = kReplace,
		        .fault       = Fault{.call = kClose, .nth = 3, .kind = ErrnoFault{EIO}},
		        .expected    = kDurabilityUncertain,
		        .destination = kNew,
		    },
		    {
		        .label    = "write-cleanup write#1 ENOSPC",
		        .scenario = kWriteCleanup,
		        .fault    = Fault{.call = kWrite, .nth = 1, .kind = ErrnoFault{ENOSPC}},
		        .expected = kInstallFailed,
		    },
		    {
		        .label    = "update write#1 ENOSPC",
		        .scenario = kUpdate,
		        .fault    = Fault{.call = kWrite, .nth = 1, .kind = ErrnoFault{ENOSPC}},
		        .expected = kInstallFailed,
		    },
		    {
		        .label       = "update fsync#2 EIO",
		        .scenario    = kUpdate,
		        .fault       = Fault{.call = kFsync, .nth = 2, .kind = ErrnoFault{EIO}},
		        .expected    = kDurabilityUncertain,
		        .destination = kNew,
		    },
		});
	}

	auto RunRow(const fs::path &root, const MatrixRow &row) -> bool {
		using howdy::native::ConfigReplaceOptions;
		using howdy::native::ConfigWriteResult;

		const auto path = root / "config.ini";
		fs::remove_all(root);
		fs::create_directory(root);
		fs::permissions(root, fs::perms::owner_all);
		if (!Expect(howdy::test::WriteConfigTestFile(path, kOldContent), "create config")) {
			return false;
		}
		auto config = ConfigReplaceOptions{
		    .lock = row.scenario == Scenario::kLock || row.scenario == Scenario::kLockSymlink ||
			        row.scenario == Scenario::kExpected || row.scenario == Scenario::kStaleContent,
		    .validation_root = {.path = root},
		};
		const std::string expected =
		    row.scenario == Scenario::kStaleContent ? kNewContent : kOldContent;
		if (row.scenario == Scenario::kStaleContent || row.scenario == Scenario::kExpected) {
			config.expected_current_content = &expected;
		}
		if (row.scenario == Scenario::kLockSymlink) {
			fs::create_symlink(path, root / "config.ini.lock");
		}
		std::vector<Fault> injected;
		if (row.fault.has_value()) {
			injected.push_back(*row.fault);
		}
		const bool keep_stage = row.scenario == Scenario::kWriteCleanup;
		if (keep_stage) {
			injected.push_back({.call = Syscall::kUnlinkat, .kind = ErrnoFault{EIO}});
		}
		const auto                count = injected.size();
		const ScopedSyscallFaults faults(std::move(injected));
		const auto                result = [&] -> ConfigWriteResult {
			if (row.scenario == Scenario::kUpdate) {
				return howdy::test::config_input::UpdateConfigValue(
				    path, {.key = "disabled", .value = "true"},
				    {.validation_root = {.path = root}});
			}
			return howdy::test::config_input::ReplaceConfigContentAtomically(
			    path, row.scenario == Scenario::kBlank ? "" : kNewContent, config);
		}();

		bool ok = Expect(faults.Fired() == count, row.label);
		ok &= Expect(result.status == row.expected, std::string(row.label) + ": " + result.message);
		ok &= Expect(howdy::test::ReadFile(path) ==
		                 (row.destination == Destination::kOld ? kOldContent : kNewContent),
		             "config on disk matches commit status");
		ok &= Expect(howdy::test::CountFilesWithPrefix(root, ".howdy-config-") ==
		                 static_cast<std::size_t>(keep_stage),
		             "staging files removed unless the injected unlink fails");
		return ok;
	}

}  // namespace

auto main() -> int {
	const auto root = fs::absolute("config-fault-matrix");
	bool       ok   = true;
	for (const auto &row : MakeCases()) {
		ok &= RunRow(root, row);
	}
	fs::remove_all(root);
	return ok ? 0 : 1;
}
