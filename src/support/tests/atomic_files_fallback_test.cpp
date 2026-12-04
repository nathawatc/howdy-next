#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"
#include "support/syscall.hpp"
#include "support_testing/syscall_faults.hpp"
#include "test_support.hpp"

#include <cerrno>
#include <filesystem>
#include <string>
#include <system_error>

#include <unistd.h>

namespace {

	auto TestNoReplaceFallback() -> bool {
		namespace fs = std::filesystem;

		bool       ok = true;
		const auto root =
		    fs::temp_directory_path() / ("howdy-atomic-files-fallback-" + std::to_string(getpid()));
		std::error_code ec;
		fs::remove_all(root, ec);
		ec.clear();
		fs::create_directories(root, ec);
		ok &= howdy::test::Expect(!ec, "creates fallback test directory");
		if (ec) {
			return false;
		}

		const auto destination = root / "destination";
		auto       staged      = howdy::native::PrepareStagedFile(destination, ".howdy-fallback-");
		ok &= howdy::test::Expect(staged.has_value(), "prepares staged fallback file");
		if (staged.has_value()) {
			using howdy::native::Syscall;
			using howdy::native::support_testing::ErrnoFault;
			using howdy::native::support_testing::ScopedSyscallFaults;
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kRenameat2, .kind = ErrnoFault{.error_number = ENOSYS}}});
			const auto staged_path = staged->Path();
			const auto result      = howdy::native::InstallStagedFile(
			    *staged, destination, howdy::native::SyncParentDirectory,
			    howdy::native::AtomicFileInstallPolicy::kNoReplaceExisting);
			ok &= howdy::test::Expect(
			    result == howdy::native::AtomicFileCommitResult::kAtomicRenameUnsupported,
			    "no-replace fallback reports the rename unsupported");
			ok &= howdy::test::Expect(!fs::exists(destination),
			                          "no-replace fallback does not create destination");
			ok &= howdy::test::Expect(!fs::exists(staged_path),
			                          "no-replace fallback removes staged file");
			ok &=
			    howdy::test::Expect(faults.Fired() == 1, "renameat2 receives the injected ENOSYS");
		}

		fs::remove_all(root, ec);
		return ok;
	}

	auto TestInterruptedRenames() -> bool {
		namespace fs = std::filesystem;
		using howdy::native::AtomicFileCommitResult;
		using howdy::native::AtomicFileInstallPolicy;
		using howdy::native::AtomicRename;
		using howdy::native::AtomicRenameMode;
		using howdy::native::AtomicRenameResult;
		using howdy::native::InstallStagedFile;
		using howdy::native::PrepareStagedFile;
		using howdy::native::ReplacePath;
		using howdy::native::SyncParentDirectory;
		using howdy::native::Syscall;
		using howdy::native::WriteAllToFd;
		using howdy::native::support_testing::ErrnoFault;
		using howdy::native::support_testing::ScopedSyscallFaults;
		using howdy::test::Expect;
		using howdy::test::ReadFile;
		using howdy::test::WriteFile;

		bool       ok = true;
		const auto root =
		    fs::temp_directory_path() / ("howdy-atomic-files-eintr-" + std::to_string(getpid()));
		std::error_code ec;
		fs::remove_all(root, ec);
		ec.clear();
		fs::create_directories(root, ec);
		ok &= Expect(!ec, "creates interrupted-rename test directory");
		if (ec) {
			return false;
		}

		// ReplacePath retries renameat on EINTR.
		{
			const auto src = root / "replace-src";
			const auto dst = root / "replace-dst";
			ok &= Expect(WriteFile(src, "updated") && WriteFile(dst, "old"),
			             "prepare ReplacePath EINTR fixture");
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kRenameat, .kind = ErrnoFault{.error_number = EINTR}}});
			ok &= Expect(ReplacePath({.from = src, .to = dst}), "ReplacePath succeeds after EINTR");
			ok &= Expect(faults.Fired() == 1 && faults.Calls(Syscall::kRenameat) == 2,
			             "ReplacePath retries renameat once after EINTR");
			ok &= Expect(ReadFile(dst) == "updated" && !fs::exists(src, ec) && !ec,
			             "ReplacePath EINTR retry commits replacement");
		}

		// AtomicRename retries renameat2 on EINTR.
		{
			const auto src = root / "atomic-src";
			const auto dst = root / "atomic-dst";
			ok &= Expect(WriteFile(src, "fresh"), "prepare AtomicRename EINTR fixture");
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kRenameat2, .kind = ErrnoFault{.error_number = EINTR}}});
			ok &= Expect(AtomicRename({.from = src, .to = dst}, AtomicRenameMode::kNoReplace) ==
			                 AtomicRenameResult::kSuccess,
			             "AtomicRename succeeds after EINTR");
			ok &= Expect(faults.Fired() == 1 && faults.Calls(Syscall::kRenameat2) == 2,
			             "AtomicRename retries renameat2 once after EINTR");
			ok &= Expect(ReadFile(dst) == "fresh" && !fs::exists(src, ec) && !ec,
			             "AtomicRename EINTR retry commits destination");
		}

		// InstallStagedFile retries EINTR uniformly for both kReplaceExisting and
		// kNoReplaceExisting.
		for (const auto policy : {
		         AtomicFileInstallPolicy::kReplaceExisting,
		         AtomicFileInstallPolicy::kNoReplaceExisting,
		     }) {
			const bool        is_replace = policy == AtomicFileInstallPolicy::kReplaceExisting;
			const std::string tag        = is_replace ? "install-replace" : "install-noreplace";
			const auto        dst        = root / (tag + "-dst");
			if (is_replace) {
				ok &= Expect(WriteFile(dst, "before"), tag + ": seed existing file");
			}
			auto staged = PrepareStagedFile(dst, ".howdy-eintr-");
			ok &= Expect(staged.has_value(), tag + ": prepare staged file");
			if (staged.has_value()) {
				const auto staged_path = staged->Path();
				ok &= Expect(WriteAllToFd(staged->Fd().Get(), "after"), tag + ": write staged");
				const Syscall expected_call = is_replace ? Syscall::kRenameat : Syscall::kRenameat2;
				const ScopedSyscallFaults faults(
				    {{.call = expected_call, .kind = ErrnoFault{.error_number = EINTR}}});
				const auto result = InstallStagedFile(*staged, dst, SyncParentDirectory, policy);
				ok &= Expect(result == AtomicFileCommitResult::kCommitted,
				             tag + ": commits durably after EINTR");
				ok &= Expect(faults.Fired() == 1 && faults.Calls(expected_call) == 2,
				             tag + ": retries rename syscall once after EINTR");
				ok &= Expect(ReadFile(dst) == "after" && !fs::exists(staged_path, ec) && !ec,
				             tag + ": installs content and removes staged path");
			}
		}

		// Non-EINTR rename failure does not retry, preserves existing destination, and cleans up.
		{
			const auto dst = root / "replace-eio-dst";
			ok &= Expect(WriteFile(dst, "keep"), "seed EIO destination");
			auto staged = PrepareStagedFile(dst, ".howdy-eio-");
			ok &= Expect(staged.has_value(), "prepare EIO staged file");
			if (staged.has_value()) {
				const auto staged_path = staged->Path();
				ok &= Expect(WriteAllToFd(staged->Fd().Get(), "discard"), "write EIO staged");
				const ScopedSyscallFaults faults(
				    {{.call = Syscall::kRenameat, .kind = ErrnoFault{.error_number = EIO}}});
				const auto result = InstallStagedFile(*staged, dst, SyncParentDirectory,
				                                      AtomicFileInstallPolicy::kReplaceExisting);
				ok &= Expect(result == AtomicFileCommitResult::kNotCommitted,
				             "EIO on ReplacePath reports kNotCommitted");
				ok &= Expect(faults.Fired() == 1 && faults.Calls(Syscall::kRenameat) == 1,
				             "EIO on ReplacePath is not retried");
				ok &= Expect(ReadFile(dst) == "keep" && !fs::exists(staged_path, ec) && !ec,
				             "EIO preserves destination and removes staged file");
			}
		}

		fs::remove_all(root, ec);
		return ok;
	}

}  // namespace

auto main() -> int {
	return (TestNoReplaceFallback() && TestInterruptedRenames()) ? 0 : 1;
}
