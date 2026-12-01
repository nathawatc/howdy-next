#include "atomic_files/commit_states.hpp"
#include "base/state_trace.hpp"
#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"
#include "support/file_lock.hpp"
#include "support/file_security.hpp"
#include "support/scoped_fd.hpp"
#include "support/syscall.hpp"
#include "support_testing/commit_trace.hpp"
#include "support_testing/syscall_faults.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

#include <sys/file.h>
#include <sys/types.h>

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
	    {.call = Syscall::kMkdirat, .fault = "EACCES", .expected = "refused"},
	    {.call = Syscall::kOpenat, .fault = "ENOENT-race", .expected = "refused"},
	    {.call = Syscall::kOpenat, .fault = "symlink-swap", .expected = "refused"},
	    {.call = Syscall::kRenameat2, .fault = "ENOSYS", .expected = "unsupported"},
	    {.call = Syscall::kUnlinkat, .fault = "EIO", .expected = "descriptor-closed"},
	    {.call = Syscall::kFlock, .fault = "EINTR", .expected = "lock-released"},
	    {.call = Syscall::kFlock, .fault = "EIO", .expected = "lock-released"},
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

}  // namespace

auto main(int argc, char **argv) -> int {
	if (argc != 2) {
		return 1;
	}
	const auto root = fs::absolute("howdy-syscall-fault-matrix");
	fs::remove_all(root);
	fs::create_directory(root);
	const Fixture fixture{.root = root, .file = root / "destination"};
	bool          ok = CheckManifest(std::span(argv, static_cast<std::size_t>(argc)).back());
	ok &= CheckAtomicWrites(fixture);
	ok &= CheckReads(fixture);
	ok &= CheckTreeAndDescriptor(fixture);
	ok &= CheckRenameAndCleanup(fixture);
	ok &= CheckUnlock(fixture);
	fs::remove_all(root);
	return ok ? 0 : 1;
}
