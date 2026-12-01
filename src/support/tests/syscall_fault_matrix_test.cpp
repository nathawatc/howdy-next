#include "atomic_files/commit_states.hpp"
#include "base/absolute_path.hpp"
#include "base/bit_flags.hpp"
#include "base/state_trace.hpp"
#include "support/atomic_files.hpp"
#include "support/capture_device_path.hpp"
#include "support/child_process.hpp"
#include "support/environment.hpp"
#include "support/fd_io.hpp"
#include "support/file_lock.hpp"
#include "support/file_security.hpp"
#include "support/passwd_lookup.hpp"
#include "support/privilege_drop.hpp"
#include "support/scoped_fd.hpp"
#include "support/syscall.hpp"
#include "support/system_log.hpp"
#include "support_testing/commit_trace.hpp"
#include "support_testing/forge_capability.hpp"
#include "support_testing/syscall_faults.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/file.h>
#include <sys/types.h>
#include <sys/wait.h>

namespace {

	using howdy::native::AtomicFileCommitResult;
	using howdy::native::Syscall;
	using howdy::native::support_testing::ErrnoFault;
	using howdy::native::support_testing::Fault;
	using howdy::native::support_testing::ScopedSyscallFaults;
	using howdy::native::support_testing::ShortTransfer;
	using howdy::test::Expect;
	namespace fs = std::filesystem;

	constexpr std::string_view kSuite = "native-howdy-fault-matrix";

	struct Fixture {
		fs::path root;
		fs::path file;
	};

	struct Row {
		Syscall          call;
		std::string_view fault;
		std::string_view expected;
	};

	struct AtomicCase {
		Row                    row;
		Fault                  fault;
		AtomicFileCommitResult result;
	};

	const auto kAtomicCases =
	    std::to_array<AtomicCase>({
	        {
	            .row =
	                {
	                    .call     = Syscall::kFstatat,
	                    .fault    = "EACCES",
	                    .expected = "unchanged",
	                },
	            .fault  = {.call = Syscall::kFstatat, .kind = ErrnoFault{EACCES}},
	            .result = AtomicFileCommitResult::kNotCommitted,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kMkostemp,
	                    .fault    = "ENOSPC",
	                    .expected = "unchanged",
	                },
	            .fault  = {.call = Syscall::kMkostemp, .kind = ErrnoFault{ENOSPC}},
	            .result = AtomicFileCommitResult::kNotCommitted,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kFchown,
	                    .fault    = "EACCES",
	                    .expected = "unchanged",
	                },
	            .fault  = {.call = Syscall::kFchown, .kind = ErrnoFault{EACCES}},
	            .result = AtomicFileCommitResult::kNotCommitted,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kFchmod,
	                    .fault    = "EIO",
	                    .expected = "unchanged",
	                },
	            .fault  = {.call = Syscall::kFchmod, .kind = ErrnoFault{EIO}},
	            .result = AtomicFileCommitResult::kNotCommitted,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kWrite,
	                    .fault    = "EDQUOT",
	                    .expected = "unchanged",
	                },
	            .fault  = {.call = Syscall::kWrite, .kind = ErrnoFault{EDQUOT}},
	            .result = AtomicFileCommitResult::kNotCommitted,
	        },
	        {
	            .row    = {.call = Syscall::kWrite, .fault = "EINTR", .expected = "durable"},
	            .fault  = {.call = Syscall::kWrite, .kind = ErrnoFault{EINTR}},
	            .result = AtomicFileCommitResult::kCommitted,
	        },
	        {
	            .row = {.call = Syscall::kWrite, .fault = "short-transfer", .expected = "durable"},
	            .fault  = {.call = Syscall::kWrite, .kind = ShortTransfer{1}},
	            .result = AtomicFileCommitResult::kCommitted,
	        },
	        {
	            .row    = {.call = Syscall::kFsync, .fault = "EINTR", .expected = "durable"},
	            .fault  = {.call = Syscall::kFsync, .kind = ErrnoFault{EINTR}},
	            .result = AtomicFileCommitResult::kCommitted,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kFsync,
	                    .fault    = "EIO-before-rename",
	                    .expected = "unchanged",
	                },
	            .fault  = {.call = Syscall::kFsync, .kind = ErrnoFault{EIO}},
	            .result = AtomicFileCommitResult::kNotCommitted,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kFsync,
	                    .fault    = "EIO-after-rename",
	                    .expected = "may-have-committed",
	                },
	            .fault  = {.call = Syscall::kFsync, .nth = 2, .kind = ErrnoFault{EIO}},
	            .result = AtomicFileCommitResult::kCommittedSyncFailed,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kClose,
	                    .fault    = "EIO-before-rename",
	                    .expected = "unchanged",
	                },
	            .fault  = {.call = Syscall::kClose, .kind = ErrnoFault{EIO}},
	            .result = AtomicFileCommitResult::kNotCommitted,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kClose,
	                    .fault    = "EIO-after-rename",
	                    .expected = "may-have-committed",
	                },
	            .fault  = {.call = Syscall::kClose, .nth = 2, .kind = ErrnoFault{EIO}},
	            .result = AtomicFileCommitResult::kCommittedSyncFailed,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kRenameat,
	                    .fault    = "EIO",
	                    .expected = "unchanged",
	                },
	            .fault  = {.call = Syscall::kRenameat, .kind = ErrnoFault{EIO}},
	            .result = AtomicFileCommitResult::kNotCommitted,
	        },
	        {
	            .row =
	                {
	                    .call     = Syscall::kOpenat,
	                    .fault    = "EACCES-after-rename",
	                    .expected = "may-have-committed",
	                },
	            .fault  = {.call = Syscall::kOpenat, .kind = ErrnoFault{EACCES}},
	            .result = AtomicFileCommitResult::kCommittedSyncFailed,
	        },
	    });

	struct ReadCase {
		Row   row;
		Fault fault;
		int   error_number;
	};

	const auto kReadCases = std::to_array<ReadCase>({
	    {
	        .row          = {.call = Syscall::kRead, .fault = "EINTR", .expected = "complete"},
	        .fault        = {.call = Syscall::kRead, .kind = ErrnoFault{EINTR}},
	        .error_number = 0,
	    },
	    {
	        .row          = {.call = Syscall::kRead, .fault = "EAGAIN", .expected = "read-error"},
	        .fault        = {.call = Syscall::kRead, .kind = ErrnoFault{EAGAIN}},
	        .error_number = EAGAIN,
	    },
	    {
	        .row   = {.call = Syscall::kRead, .fault = "short-transfer", .expected = "complete"},
	        .fault = {.call = Syscall::kRead, .kind = ShortTransfer{1}},
	        .error_number = 0,
	    },
	    {
	        .row          = {.call = Syscall::kPread, .fault = "EINTR", .expected = "complete"},
	        .fault        = {.call = Syscall::kPread, .kind = ErrnoFault{EINTR}},
	        .error_number = 0,
	    },
	    {
	        .row          = {.call = Syscall::kPread, .fault = "EIO", .expected = "read-error"},
	        .fault        = {.call = Syscall::kPread, .kind = ErrnoFault{EIO}},
	        .error_number = EIO,
	    },
	    {
	        .row   = {.call = Syscall::kPread, .fault = "short-transfer", .expected = "complete"},
	        .fault = {.call = Syscall::kPread, .kind = ShortTransfer{1}},
	        .error_number = 0,
	    },
	});

	constexpr auto kOtherRows = std::to_array<Row>({
	    {.call = Syscall::kOpenat, .fault = "EACCES", .expected = "refused"},
	    {.call = Syscall::kFstat, .fault = "EIO", .expected = "refused"},
	    {.call = Syscall::kFstat, .fault = "unlinked-descriptor", .expected = "refused"},
	    {.call = Syscall::kFcntl, .fault = "EIO", .expected = "refused"},
	    {
	        .call     = Syscall::kFcntl,
	        .fault    = "EIO-set-close-on-exec",
	        .expected = "descriptor-closed",
	    },
	    {.call = Syscall::kMkdirat, .fault = "EACCES", .expected = "refused"},
	    {.call = Syscall::kOpenat, .fault = "ENOENT-race", .expected = "refused"},
	    {.call = Syscall::kOpenat, .fault = "symlink-swap", .expected = "refused"},
	    {.call = Syscall::kRenameat2, .fault = "ENOSYS", .expected = "unsupported"},
	    {.call = Syscall::kUnlinkat, .fault = "EIO", .expected = "descriptor-closed"},
	    {.call = Syscall::kFlock, .fault = "EINTR", .expected = "lock-released"},
	    {.call = Syscall::kFlock, .fault = "EIO", .expected = "lock-released"},
	    {.call = Syscall::kSetenv, .fault = "ENOMEM", .expected = "unchanged"},
	    {.call = Syscall::kUnsetenv, .fault = "EINVAL", .expected = "unchanged"},
	    {.call = Syscall::kNoNewPrivileges, .fault = "EPERM", .expected = "drop-refused"},
	    {.call = Syscall::kInitgroups, .fault = "EPERM", .expected = "drop-refused"},
	    {.call = Syscall::kPipe2, .fault = "EMFILE", .expected = "editor-not-started"},
	    {.call = Syscall::kFork, .fault = "EAGAIN", .expected = "editor-not-started"},
	    {.call = Syscall::kPosixSpawn, .fault = "ENOENT", .expected = "spawn-error"},
	    {.call = Syscall::kWaitpid, .fault = "EINTR", .expected = "reaped"},
	    {.call = Syscall::kWaitpid, .fault = "ECHILD", .expected = "status-lost"},
	    {.call = Syscall::kFstatat, .fault = "EIO-capture-device", .expected = "refused"},
	    {.call = Syscall::kFstatat, .fault = "ENOENT-capture-device", .expected = "absent"},
	    {.call = Syscall::kSyslog, .fault = "ENOTCONN", .expected = "warning-dropped"},
	});

	auto RowText(const Row &row) -> std::string {
		return std::string(howdy::native::SyscallName(row.call)) + '\t' + std::string(row.fault) +
		       '\t' + std::string(row.expected) + '\t' + std::string(kSuite);
	}

	auto CheckManifest(const fs::path &path) -> bool {
		std::set<std::string> expected;
		std::set<Syscall>     calls;
		const auto            add = [&](const Row &row) -> void {
			expected.insert(RowText(row));
			calls.insert(row.call);
		};
		for (const auto &test : kAtomicCases) {
			add(test.row);
		}
		for (const auto &test : kReadCases) {
			add(test.row);
		}
		for (const auto &row : kOtherRows) {
			add(row);
		}
		bool ok = true;
		for (const auto call : howdy::native::kAllSyscalls) {
			ok &= Expect(calls.contains(call), howdy::native::SyscallName(call));
		}
		std::ifstream matrix(path);
		std::string   line;
		while (std::getline(matrix, line)) {
			if (line.empty() || line.starts_with('#')) {
				continue;
			}
			ok &= Expect(expected.erase(line) == 1, line);
		}
		for (const auto &missing : expected) {
			std::cerr << "HOWDY-FAULT-CELL " << path.string() << ":1: missing " << missing
			          << "\n  why:  INV-SUP-003: support fault tests and matrix must agree"
			          << "\n  fix:  add the row shown above to the matrix"
			          << "\n  docs: docs/INVARIANTS.md (INV-SUP-003)\n";
			ok = false;
		}
		return ok && matrix.eof();
	}

	auto CheckAtomicWrites(const Fixture &fixture) -> bool {
		using howdy::native::StateTransition;
		using howdy::native::atomic_files_detail::CommitStateName;
		using howdy::native::atomic_files_detail::kCommitStates;
		using TracedEdge = std::pair<std::string_view, std::string_view>;
		std::set<TracedEdge>                                    traced;
		const howdy::native::support_testing::ScopedCommitTrace trace({
		    .context = &traced,
		    .record  = [](void *context, const StateTransition &edge) -> void {
			    static_cast<std::set<TracedEdge> *>(context)->emplace(edge.from, edge.to);
		    },
		});
		bool                                                    ok = true;
		for (const auto &test : kAtomicCases) {
			ok &= Expect(howdy::test::WriteFile(fixture.file, "old"), "write old destination");
			const ScopedSyscallFaults faults({test.fault});
			const auto                result = howdy::native::WriteAtomicFile(fixture.file, "new");
			ok &= Expect(faults.Fired() == 1 && result == test.result, RowText(test.row));
			const bool committed = howdy::native::AtomicFileMayHaveCommitted(result);
			ok &= Expect(howdy::test::ReadFile(fixture.file) == (committed ? "new" : "old"),
			             "destination content matches commit outcome");
			for (const auto &entry : fs::directory_iterator(fixture.root)) {
				ok &= Expect(entry.path() == fixture.file, "no staged file remains");
			}
		}
		for (const auto &edge : kCommitStates.Edges()) {
			ok &= Expect(traced.erase({CommitStateName(edge.from), CommitStateName(edge.to)}) == 1,
			             std::string(CommitStateName(edge.from)) + " -> " +
			                 std::string(CommitStateName(edge.to)));
		}
		return Expect(traced.empty(), "trace contains only declared commit edges") && ok;
	}

	auto CheckReads(const Fixture &fixture) -> bool {
		bool ok = Expect(howdy::test::WriteFile(fixture.file, "content"), "write read fixture");
		for (const auto &test : kReadCases) {
			const howdy::native::ScopedFd fd(open(fixture.file.c_str(), O_RDONLY | O_CLOEXEC));
			const ScopedSyscallFaults     faults({test.fault});
			const auto                    result = howdy::native::ReadFdToStringBounded({
			    .fd        = fd.Get(),
			    .max_bytes = 64,
			    .offset = test.row.call == Syscall::kPread ? std::optional<off_t>(0) : std::nullopt,
			});
			ok &= Expect(faults.Fired() == 1 && result.error_number == test.error_number &&
			                 result.read_error == (test.error_number != 0) &&
			                 result.output == (test.error_number == 0 ? "content" : ""),
			             RowText(test.row));
		}
		return ok;
	}

	auto CheckTreeAndDescriptor(const Fixture &fixture) -> bool {
		bool       ok     = true;
		const auto leaf   = fixture.root / "child";
		const auto create = [&] -> howdy::native::SecurePathCheckResult {
			return howdy::native::CreateSecureDirectoryTree(leaf, "fault fixture", 0700, 0700,
			                                                geteuid(), {fixture.root});
		};
		for (const auto call : {Syscall::kOpenat, Syscall::kMkdirat}) {
			const ScopedSyscallFaults faults({{.call = call, .kind = ErrnoFault{EACCES}}});
			const auto                result = create();
			ok &= Expect(!result.ok && result.error_code == EACCES && faults.Fired() == 1 &&
			                 !fs::exists(leaf),
			             "tree open and mkdir errors refuse creation");
		}
		{
			const ScopedSyscallFaults faults({
			    {
			        .call = Syscall::kOpenat,
			        .nth  = 3,
			        .kind =
			            howdy::native::support_testing::Interpose{
			                .before = [&leaf] -> void {
				                fs::remove(leaf);
			                },
			            },
			    },
			});
			const auto                vanished = create();
			ok &= Expect(!vanished.ok && vanished.error_code == ENOENT && faults.Fired() == 1 &&
			                 !fs::exists(leaf),
			             "directory removed between mkdir and open fails closed");
		}
		{
			const auto outside = fixture.root / "other";
			fs::create_directory(outside);
			const ScopedSyscallFaults faults({
			    {
			        .call = Syscall::kOpenat,
			        .nth  = 3,
			        .kind =
			            howdy::native::support_testing::Interpose{
			                .before = [&] -> void {
				                fs::remove(leaf);
				                fs::create_directory_symlink(outside, leaf);
			                },
			            },
			    },
			});
			ok &= Expect(!create().ok && faults.Fired() == 1 && fs::is_empty(outside),
			             "symlink replacement between mkdir and open is refused");
		}
		const howdy::native::ScopedFd fd(open(fixture.file.c_str(), O_RDONLY | O_CLOEXEC));
		for (const auto call : {Syscall::kFstat, Syscall::kFcntl}) {
			const ScopedSyscallFaults faults({{.call = call, .kind = ErrnoFault{EIO}}});
			const auto                result =
			    call == Syscall::kFstat
			        ? howdy::native::CheckSecureRootOwnedFd(fd.Get(), fixture.file, "fault fixture")
			        : howdy::native::CheckReadOnlyFd(fd.Get(), fixture.file, "fault fixture");
			ok &= Expect(!result.ok && result.error_code == EIO && faults.Fired() == 1,
			             "descriptor inspection errors fail closed");
		}
		{
			const ScopedSyscallFaults faults({
			    {
			        .call = Syscall::kFstat,
			        .kind =
			            howdy::native::support_testing::Interpose{
			                .before = [&] -> void {
				                fs::remove(fixture.file);
			                },
			            },
			    },
			});
			const auto                result =
			    howdy::native::CheckSecureRootOwnedFd(fd.Get(), fixture.file, "fault fixture");
			ok &= Expect(!result.ok && result.error_message.contains("must not be hard-linked") &&
			                 faults.Fired() == 1,
			             "descriptor whose inode was unlinked fails the single-link check");
		}
		return ok;
	}

	auto CheckRenameAndCleanup(const Fixture &fixture) -> bool {
		bool ok     = true;
		auto staged = howdy::native::PrepareStagedFile(fixture.file, ".staged-");
		if (!staged) {
			(void)Expect(false, "stages cleanup fixture");
			return false;
		}
		{
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kRenameat2, .kind = ErrnoFault{ENOSYS}}});
			const auto result = howdy::native::InstallStagedFile(
			    *staged, fixture.file, howdy::native::SyncParentDirectory,
			    howdy::native::AtomicFileInstallPolicy::kNoReplaceExisting);
			ok &= Expect(result == AtomicFileCommitResult::kAtomicRenameUnsupported &&
			                 faults.Fired() == 1 && !fs::exists(fixture.file),
			             "unsupported atomic rename leaves destination absent");
		}
		staged = howdy::native::PrepareStagedFile(fixture.file, ".staged-");
		if (!staged) {
			(void)Expect(false, "stages unlink-failure fixture");
			return false;
		}
		const auto path = staged->Path();
		const int  fd   = staged->Fd().Get();
		{
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kUnlinkat, .kind = ErrnoFault{EIO}}});
			staged->Cleanup();
			ok &= Expect(!staged->Fd().Valid() && fcntl(fd, F_GETFD) == -1 && errno == EBADF &&
			                 fs::exists(path) && faults.Fired() == 1,
			             "cleanup closes the descriptor even when unlink fails");
		}
		fs::remove(path);
		return ok;
	}

	auto CheckUnlock(const Fixture &fixture) -> bool {
		bool ok = true;
		for (const auto error : {EINTR, EIO}) {
			howdy::native::ScopedFd fd(
			    open(fixture.file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600));
			if (!Expect(fd.Valid() && flock(fd.Get(), LOCK_EX | LOCK_NB) == 0, "takes lock")) {
				return false;
			}
			howdy::native::ScopedFileLock lock(std::move(fd));
			const ScopedSyscallFaults     faults(
			    {{.call = Syscall::kFlock, .kind = ErrnoFault{error}}});
			lock.Release();
			const howdy::native::ScopedFd other(open(fixture.file.c_str(), O_RDWR | O_CLOEXEC));
			ok &= Expect(faults.Fired() == 1 &&
			                 faults.Calls(Syscall::kFlock) == (error == EINTR ? 2 : 1) &&
			                 lock.Get() == -1 && flock(other.Get(), LOCK_EX | LOCK_NB) == 0,
			             "unlock retries EINTR and closes the sole descriptor on error");
		}
		return ok;
	}

	auto CheckInheritedCloseOnExec(const Fixture &fixture) -> bool {
		using howdy::native::TakeInheritedFd;
		const auto simulate_exec = [&fixture] -> howdy::native::ScopedFd {
			howdy::native::ScopedFd fd(
			    open(fixture.file.c_str(), O_RDONLY | O_CREAT | O_CLOEXEC, 0600));
			if (fd.Valid() && fcntl(fd.Get(), F_SETFD, 0) != 0) {
				fd.Reset();
			}
			return fd;
		};
		auto       incoming = simulate_exec();
		const auto valid    = TakeInheritedFd(incoming.Release());
		bool       ok =
		    Expect(valid && howdy::native::HasAnyBits(fcntl(valid->Get(), F_GETFD), FD_CLOEXEC),
			       "inherited file is owned with close-on-exec set");
		incoming         = simulate_exec();
		const int failed = incoming.Release();
		if (!Expect(failed >= 0, "open an inherited file before injecting the flag failure")) {
			return false;
		}
		const ScopedSyscallFaults faults({
		    {.call = Syscall::kFcntl, .nth = 2, .kind = ErrnoFault{EIO}},
		});
		const auto                refused = TakeInheritedFd(failed);
		ok &= Expect(!refused && faults.Fired() == 1 && fcntl(failed, F_GETFD) == -1 &&
		                 errno == EBADF,
		             "close-on-exec failure closes the inherited file");
		return ok;
	}

	auto CheckEnvironment() -> bool {
		namespace env                   = howdy::native::environment;
		constexpr std::string_view name = "HOWDY_FAULT_MATRIX_ENV";
		bool           ok = Expect(!env::SetEnv(name, "original"), "sets environment fixture");
		const auto     original = env::GetEnv(name);
		constexpr auto names    = std::to_array<std::string_view>({
		    {},
		    "bad=key",
		    std::string_view("bad\0key", 7),
		});
		for (const auto invalid : names) {
			ok &= Expect(!env::GetEnv(invalid) && !env::SecureGetEnv(invalid) &&
			                 env::SetEnv(invalid, "bad") == std::errc::invalid_argument &&
			                 env::UnsetEnv(invalid) == std::errc::invalid_argument,
			             "all environment operations reject malformed keys");
		}
		ok &= Expect(env::SetEnv(name, std::string_view("bad\0value", 9)) ==
		                 std::errc::invalid_argument,
		             "setting an environment value rejects an embedded NUL");
		{
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kSetenv, .kind = ErrnoFault{ENOMEM}}});
			ok &= Expect(env::SetEnv(name, "replacement") == std::errc::not_enough_memory &&
			                 env::GetEnv(name) == "original" && faults.Fired() == 1,
			             "failed setting reports the error and preserves the environment");
		}
		{
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kUnsetenv, .kind = ErrnoFault{EINVAL}}});
			ok &= Expect(env::UnsetEnv(name) == std::errc::invalid_argument &&
			                 env::GetEnv(name) == "original" && faults.Fired() == 1,
			             "failed removal reports the error and preserves the environment");
		}
		const auto installed_empty = !env::SetEnv(name, "");
		ok &= Expect(installed_empty && env::GetEnv(name) == "" && original == "original",
		             "environment reads own the value and distinguish empty from absent");
		const auto removed = !env::UnsetEnv(name);
		ok &= Expect(removed && !env::GetEnv(name), "successful removal leaves the key absent");
		return ok;
	}

	auto CheckChildWait(const howdy::native::PermanentlyDroppedPrivileges &proof,
	                    const howdy::native::AbsolutePath                 &program) -> bool {
		using howdy::native::ChildCommand;
		using howdy::native::ChildStatus;
		using howdy::native::ForegroundEditorCommand;
		using howdy::native::RunChildAsUser;
		using howdy::native::RunForegroundEditor;

		const std::array   arguments{program.Path().string(), std::string("--child-success")};
		const ChildCommand command{.program = &program, .arguments = arguments};
		bool               ok = true;
		{
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kPosixSpawn, .kind = ErrnoFault{ENOENT}}});
			const auto result = RunChildAsUser(proof, command);
			ok &= Expect(result.status == ChildStatus::kSpawnFailed && result.code == ENOENT &&
			                 faults.Fired() == 1 && faults.Calls(Syscall::kWaitpid) == 0,
			             "spawn failure skips waiting");
		}
		for (const int error : {EINTR, ECHILD}) {
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kWaitpid, .kind = ErrnoFault{error}}});
			const auto result = RunChildAsUser(proof, command);
			ok &= Expect(faults.Fired() == 1 &&
			                 result.status ==
			                     (error == EINTR ? ChildStatus::kExited : ChildStatus::kStatusLost),
			             "waiting retries EINTR and reports an unavailable exit status");
			if (error == ECHILD) {
				int status = 0;
				ok &= Expect(waitpid(-1, &status, 0) > 0 && WIFEXITED(status),
				             "test reaps the child whose wait was injected");
			}
		}
		const ForegroundEditorCommand editor{
		    .preference = program.Path().string(),
		    .edit_path  = program,
		};
		const auto setup_failures = std::to_array<Fault>({
		    {.call = Syscall::kPipe2, .kind = ErrnoFault{EMFILE}},
		    {.call = Syscall::kFork, .kind = ErrnoFault{EAGAIN}},
		});
		for (const auto &fault : setup_failures) {
			const ScopedSyscallFaults faults({fault});
			const auto                result = RunForegroundEditor(editor, std::nullopt);
			ok &= Expect(result.status == ChildStatus::kSpawnFailed && faults.Fired() == 1 &&
			                 faults.Calls(Syscall::kWaitpid) == 0,
			             "editor setup failure skips waiting");
		}
		return ok;
	}

	auto CheckChildProcessFaults(const howdy::native::AbsolutePath &program) -> bool {
		using howdy::native::ConfirmUnprivilegedProcess;
		using howdy::native::DropPrivilegesPermanently;
		using howdy::native::LookupPasswdByName;
		using howdy::native::support_testing::InvokingUserTestAccess;

		auto account = LookupPasswdByName("nobody");
		if (!account || account->uid == 0) {
			return Expect(false, "non-root identity fixture exists");
		}
		const auto user = InvokingUserTestAccess::ForgeForTest(std::move(*account));
		bool       ok   = true;
		for (const auto call : {Syscall::kNoNewPrivileges, Syscall::kInitgroups}) {
			const auto                uid = geteuid();
			const ScopedSyscallFaults faults({{.call = call, .kind = ErrnoFault{EPERM}}});
			const auto                proof = DropPrivilegesPermanently(user);
			ok &= Expect(!proof && proof.error().error_number == EPERM && faults.Fired() == 1 &&
			                 geteuid() == uid,
			             "refused drop cannot produce a privilege proof");
		}

		const pid_t child = fork();
		if (child == 0) {
			const auto proof =
			    geteuid() == 0 ? DropPrivilegesPermanently(user) : ConfirmUnprivilegedProcess();
			std::_Exit(proof && CheckChildWait(*proof, program) ? EXIT_SUCCESS : EXIT_FAILURE);
		}
		int status = 0;
		return Expect(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) &&
		                  WEXITSTATUS(status) == 0,
		              "child process fault fixture passes") &&
		       ok;
	}

	auto CheckCaptureDevice() -> bool {
		using howdy::native::CaptureDeviceError;
		using howdy::native::ResolveCaptureDevice;
		bool ok = true;
		{
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kFstatat, .kind = ErrnoFault{EIO}}});
			const auto rejected = ResolveCaptureDevice("/dev/video0");
			ok &= Expect(!rejected && rejected.error() == CaptureDeviceError::kLookupFailed &&
			                 faults.Fired() == 1,
			             "camera probe rejects an unexpected lookup error");
		}
		{
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kFstatat, .kind = ErrnoFault{ENOENT}}});
			const auto missing = ResolveCaptureDevice("/dev/video0");
			ok &= Expect(missing && !missing->Present() && faults.Fired() == 1,
			             "camera probe distinguishes a device that is absent");
		}
		return ok;
	}

	auto CheckWarningLog() -> bool {
		const ScopedSyscallFaults faults({
		    {.call = Syscall::kSyslog, .nth = 1, .kind = ErrnoFault{ENOTCONN}},
		    {.call = Syscall::kSyslog, .nth = 2, .kind = ErrnoFault{ENOTCONN}},
		});
		howdy::native::system_log::WriteAuthWarnings("howdy-fault-matrix", "first\n\nsecond\n");
		return Expect(faults.Fired() == 2 && faults.Calls(Syscall::kSyslog) == 2,
		              "logging drops unavailable messages and ignores blank lines");
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	if (argc != 2) {
		return 1;
	}
	const auto arguments = std::span(argv, static_cast<std::size_t>(argc));
	if (std::string_view(arguments.back()) == "--child-success") {
		return 0;
	}
	const auto program = howdy::native::AbsolutePath::Parse(
	    fs::absolute(arguments.front()).lexically_normal().native());
	if (!program) {
		return 1;
	}
	const auto root = fs::absolute("howdy-syscall-fault-matrix");
	fs::remove_all(root);
	fs::create_directory(root);
	const Fixture fixture{.root = root, .file = root / "destination"};
	bool          ok = CheckManifest(arguments.back());
	ok &= CheckAtomicWrites(fixture);
	ok &= CheckReads(fixture);
	ok &= CheckTreeAndDescriptor(fixture);
	ok &= CheckRenameAndCleanup(fixture);
	ok &= CheckUnlock(fixture);
	ok &= CheckEnvironment();
	ok &= CheckChildProcessFaults(*program);
	ok &= CheckCaptureDevice();
	ok &= CheckWarningLog();
	ok &= CheckInheritedCloseOnExec(fixture);
	fs::remove_all(root);
	return ok ? 0 : 1;
}
