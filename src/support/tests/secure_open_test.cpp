#include "base/absolute_path.hpp"
#include "base/path_component.hpp"
#include "support/fd_io.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"
#include "support/staged_file.hpp"
#include "support/syscall.hpp"
#include "support/trust_policy.hpp"
#include "support_testing/syscall_faults.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <filesystem>
#include <string_view>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

#include <sys/stat.h>

namespace {

	namespace fs = std::filesystem;
	using howdy::native::AbsolutePath;
	using howdy::native::PathComponent;
	using howdy::native::SecureOpenErrorKind;
	using howdy::native::TrustPolicy;
	using howdy::native::ValidatedAccess;
	using howdy::native::ValidatedDirFd;
	using howdy::test::Expect;

	auto CheckFiles(const fs::path &root, const ValidatedDirFd &directory,
	                const TrustPolicy &policy) -> bool {
		using howdy::native::AdoptValidatedFile;
		using howdy::native::OpenValidatedFile;
		using howdy::native::ScopedFd;
		using enum ValidatedAccess;

		const auto file = root / "file";
		bool       ok   = Expect(howdy::test::WriteFile(file, "data"), "create secure file");
		fs::create_symlink(file, root / "symlink");
		fs::create_directory(root / "directory");
		ok &= Expect(mkfifo((root / "fifo").c_str(), 0600) == 0, "create FIFO");
		ok &= Expect(howdy::test::WriteFile(root / "empty", ""), "create empty file");
		for (const std::string_view name : {"file", "symlink", "directory", "fifo", "empty"}) {
			const auto component = PathComponent::Parse(name);
			if (!component) {
				return false;
			}
			ok &= Expect(OpenValidatedFile<kReadOnly>(directory, *component, policy).has_value() ==
			                 (name == "file"),
			             name);
			ok &= Expect(OpenValidatedFile<kReadWrite>(directory, *component, policy).has_value() ==
			                 (name == "file"),
			             name);
		}

		struct AccessCase {
			int                 flags;
			SecureOpenErrorKind expected;
		};

		constexpr auto cases = std::to_array<AccessCase>({
		    {.flags = O_RDONLY, .expected = SecureOpenErrorKind::kMissingCloseOnExec},
		    {.flags = O_RDWR | O_CLOEXEC, .expected = SecureOpenErrorKind::kWrongAccess},
		    {.flags = O_PATH | O_CLOEXEC, .expected = SecureOpenErrorKind::kWrongAccess},
		});
		for (const auto &test : cases) {
			ScopedFd   fd(open(file.c_str(), test.flags));
			const int  original_fd = fd.Get();
			const auto result      = AdoptValidatedFile<kReadOnly>(std::move(fd), policy);
			ok &= Expect(!result && result.error().kind == test.expected &&
			                 fcntl(original_fd, F_GETFD) == -1 && errno == EBADF,
			             "adoption consumes and rejects an unsuitable descriptor");
		}
		const auto component = PathComponent::Parse("file");
		if (!component) {
			return false;
		}
		fs::create_hard_link(file, root / "other");
		const auto linked = OpenValidatedFile<kReadOnly>(directory, *component, policy);
		ok &= Expect(!linked && linked.error().kind == SecureOpenErrorKind::kLinkCount,
		             "hard links are refused");
		return ok;
	}

	auto CheckLock(const fs::path &root, const ValidatedDirFd &directory) -> bool {
		using howdy::native::AcquireValidatedLock;
		using howdy::native::Syscall;
		using howdy::native::support_testing::Interpose;
		using howdy::native::support_testing::ScopedSyscallFaults;

		const auto name = PathComponent::Parse("lock");
		if (!name) {
			return false;
		}
		const TrustPolicy policy{.owner = geteuid()};
		{
			const auto lock = AcquireValidatedLock(directory, *name, policy);
			if (!Expect(lock.has_value(), "acquire lock")) {
				return false;
			}
		}
		bool                      replaced = false;
		const ScopedSyscallFaults faults({
		    {
		        .call = Syscall::kFlock,
		        .kind =
		            Interpose{
		                .before = [&root, &replaced] -> void {
			                fs::rename(root / "lock", root / "old-lock");
			                replaced = howdy::test::WriteFile(root / "lock", "");
		                },
		            },
		    },
		});
		const auto                raced = AcquireValidatedLock(directory, *name, policy);
		return Expect(replaced, "replace lock during acquisition") &&
		       Expect(!raced && raced.error().kind == SecureOpenErrorKind::kPathReplaced &&
		                  faults.Fired() == 1,
		              "locked inode must still be named by the validated directory");
	}

	auto CheckStaging(const fs::path &root, const ValidatedDirFd &directory) -> bool {
		using howdy::native::CommitOutcome;
		using howdy::native::StageFile;
		using howdy::native::Syscall;
		using howdy::native::support_testing::ErrnoFault;
		using howdy::native::support_testing::ScopedSyscallFaults;
		const auto destination = PathComponent::Parse("destination");
		if (!destination) {
			return false;
		}
		auto staged = StageFile(directory, *destination);
		if (!staged) {
			return false;
		}
		bool       ok = Expect(howdy::native::WriteAllToFd(staged->Descriptor().Get(), "new"),
		                       "writes staged data");
		const auto moved_root = root.parent_path() / "howdy-secure-open-moved";
		fs::rename(root, moved_root);
		fs::create_directory(root);
		{
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kFsync, .nth = 2, .kind = ErrnoFault{EIO}}});
			ok &= Expect(std::move(*staged).Commit() == CommitOutcome::kMayHaveCommitted &&
			                 faults.Fired() == 1,
			             "post-rename directory sync failure still reports a possible commit");
		}
		ok &= Expect(!fs::exists(root / "destination") &&
		                 howdy::test::ReadFile(moved_root / "destination") == "new",
		             "rename stays in the pinned directory when its pathname is replaced");
		fs::remove(root);
		fs::rename(moved_root, root);

		const auto eintr_destination = PathComponent::Parse("eintr-destination");
		if (!eintr_destination) {
			return false;
		}
		auto eintr_staged = StageFile(directory, *eintr_destination);
		if (!eintr_staged) {
			return false;
		}
		ok &= Expect(howdy::native::WriteAllToFd(eintr_staged->Descriptor().Get(), "retried"),
		             "writes EINTR staged data");
		{
			const ScopedSyscallFaults faults(
			    {{.call = Syscall::kRenameat, .kind = ErrnoFault{EINTR}}});
			ok &= Expect(std::move(*eintr_staged).Commit() == CommitOutcome::kDurable &&
			                 faults.Fired() == 1 && faults.Calls(Syscall::kRenameat) == 2,
			             "ValidatedStagedFile::Commit retries renameat on EINTR");
		}
		ok &= Expect(howdy::test::ReadFile(root / "eintr-destination") == "retried",
		             "EINTR-retried staged commit installs content");
		return ok;
	}

}  // namespace

auto main() -> int {
	const auto root = fs::absolute("howdy-secure-open");
	fs::remove_all(root);
	fs::create_directory(root);
	const auto path = AbsolutePath::Parse(root.native());
	if (!path) {
		return 1;
	}
	const TrustPolicy policy{.owner = geteuid(), .allow_empty = false};
	const auto        directory = howdy::native::OpenValidatedDirectory(*path, policy, {root});
	if (!directory) {
		return 1;
	}
	bool ok = CheckFiles(root, *directory, policy);
	ok &= CheckLock(root, *directory);
	ok &= CheckStaging(root, *directory);
	const auto child = AbsolutePath::Parse((root / "directory").native());
	if (!child) {
		return 1;
	}
	ok &= Expect(chmod(child->Path().c_str(), 0777) == 0, "make directory unsafe");
	const auto unsafe = howdy::native::OpenValidatedDirectory(*child, policy, {root});
	ok &= Expect(!unsafe && unsafe.error().kind == SecureOpenErrorKind::kForbiddenMode,
	             "walk refuses a writable directory");
	fs::remove_all(root);
	return ok ? 0 : 1;
}
