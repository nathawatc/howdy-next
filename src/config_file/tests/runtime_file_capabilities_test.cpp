#include "base/absolute_path.hpp"
#include "base/user_names.hpp"
#include "config_file/secure_config_open.hpp"
#include "config_file/verified_config_fd.hpp"
#include "config_file_testing/open_hooks.hpp"
#include "storage_readiness/user_model_descriptor.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/verified_model_fd.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"
#include "support/syscall.hpp"
#include "support_testing/syscall_faults.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

#include <sys/stat.h>

namespace {

	namespace fs = std::filesystem;
	using howdy::native::AbsolutePath;
	using howdy::native::ModelUserName;
	using howdy::native::ScopedFd;
	using howdy::native::SecureOpenErrorKind;
	using howdy::native::VerifiedConfigFd;
	using howdy::native::VerifiedModelFd;
	using howdy::native::VerifyInheritedConfigFd;
	using howdy::native::VerifyInheritedModelFd;
	using howdy::test::Expect;
	using howdy::test::WriteFile;

	static_assert(std::is_move_constructible_v<VerifiedConfigFd>);
	static_assert(std::is_move_constructible_v<VerifiedModelFd>);
	static_assert(!std::is_copy_constructible_v<VerifiedConfigFd>);
	static_assert(!std::is_copy_constructible_v<VerifiedModelFd>);
	static_assert(!std::is_constructible_v<VerifiedConfigFd, ScopedFd>);
	static_assert(!std::is_constructible_v<VerifiedModelFd, ScopedFd>);

	template <typename Verifier>
	auto CheckInherited(Verifier verify, const fs::path &root, bool allow_empty) -> bool {
		using enum SecureOpenErrorKind;

		constexpr int read_only = O_RDONLY | O_CLOEXEC | O_NONBLOCK;

		struct Case {
			std::string_view                   name;
			int                                flags = read_only;
			std::optional<SecureOpenErrorKind> error;
			bool                               wrong_owner = false;
			bool                               unlinked    = false;
		};

		const auto cases = std::to_array<Case>({
		    {.name = "regular"},
		    {.name = "regular", .flags = O_RDONLY, .error = kMissingCloseOnExec},
		    {.name = "regular", .flags = O_WRONLY | O_CLOEXEC, .error = kWrongAccess},
		    {.name = "regular", .flags = O_RDWR | O_CLOEXEC, .error = kWrongAccess},
		    {.name = "regular", .flags = O_PATH | O_CLOEXEC, .error = kWrongAccess},
		    {.name = "regular", .error = kWrongOwner, .wrong_owner = true},
		    {.name = "group-writable", .error = kForbiddenMode},
		    {.name = "world-writable", .error = kForbiddenMode},
		    {.name = "directory", .error = kWrongType},
		    {.name = "fifo", .error = kWrongType},
		    {.name = "hard-link", .error = kLinkCount},
		    {.name = "removed", .error = kUnlinked, .unlinked = true},
		    {.name = "empty", .error = allow_empty ? std::nullopt : std::optional{kEmptyFile}},
		});

		bool ok = true;
		for (const auto &test : cases) {
			const auto name = root / test.name;
			if (test.unlinked) {
				ok &= Expect(WriteFile(name, "data"), "create file to unlink after opening");
			}
			ScopedFd fd(open(name.c_str(), test.flags));
			if (!Expect(fd.Valid(), test.name)) {
				return false;
			}
			if (test.unlinked) {
				ok &= Expect(fs::remove(name), "unlink while descriptor remains open");
			}
			const int  original = fd.Get();
			const auto result =
			    verify(std::move(fd), test.wrong_owner ? geteuid() + 1U : geteuid());
			if (test.error) {
				ok &= Expect(!result && result.error().kind == *test.error, test.name);
				ok &= Expect(fcntl(original, F_GETFD) == -1 && errno == EBADF,
				             "a refused descriptor is closed");
			} else {
				ok &= Expect(result && result->Descriptor().Get() == original, test.name);
			}
		}

		const auto invalid = verify(ScopedFd{}, geteuid());
		return Expect(!invalid && invalid.error().error_number == EBADF, "invalid descriptor") &&
		       ok;
	}

	auto CheckPathBasedModel(const fs::path &root) -> bool {
		using howdy::native::OpenUserModelDescriptor;
		using howdy::native::UserModelDescriptorStatus;
		using howdy::native::UserModelLocation;

		const auto parsed = AbsolutePath::Parse(root.native());
		bool       ok     = Expect(parsed.has_value(), "parse model directory");
		if (!parsed) {
			return false;
		}
		const UserModelLocation location{
		    .models_dir      = *parsed,
		    .owner_uid       = geteuid(),
		    .validation_root = {.path = root},
		};
		for (const auto name : std::to_array<std::string_view>({
		         "regular",
		         "missing",
		         "empty",
		         "group-writable",
		         "world-writable",
		         "directory",
		         "fifo",
		         "hard-link",
		         "symlink",
		     })) {
			const auto user = ModelUserName::Parse(name);
			if (!user) {
				return Expect(false, name);
			}
			const auto opened = OpenUserModelDescriptor(location, *user);
			if (name == "regular") {
				ok &= Expect(opened && opened->Descriptor().Valid(), name);
			} else {
				const auto status = name == "missing" ? UserModelDescriptorStatus::kMissing
				                                      : UserModelDescriptorStatus::kInvalidStorage;
				ok &= Expect(!opened && opened.error().status == status, name);
			}
		}

		auto user = ModelUserName::Parse("regular");
		if (!user) {
			return false;
		}
		ok &= Expect(chmod(root.c_str(), 0770) == 0, "make model directory group writable");
		const auto insecure = OpenUserModelDescriptor(location, *user);
		ok &= Expect(!insecure &&
		                 insecure.error().status == UserModelDescriptorStatus::kInvalidStorage,
		             "verified model open validates the directory tree");
		ok &= Expect(chmod(root.c_str(), 0700) == 0, "restore test directory mode");
		const auto name       = std::move(*user);
		const auto moved_from = OpenUserModelDescriptor(location, *user);
		ok &= Expect(name.Get() == "regular" && !moved_from &&
		                 moved_from.error().status == UserModelDescriptorStatus::kInvalidUser,
		             "a moved-from username cannot name a model file");
		return ok;
	}

	auto CheckConfigReopenLimit(const fs::path &root) -> bool {
		const auto config = root / "config.ini";
		const auto next   = root / "config.next";
		const auto path   = AbsolutePath::Parse(config.native());
		if (!path || !Expect(WriteFile(config, "# initial config"), "create config")) {
			return false;
		}
		int                                                   opens    = 0;
		bool                                                  replaced = true;
		const howdy::native::config_file_testing::ScopedHooks hooks([&] -> void {
			++opens;
			replaced &= WriteFile(next, "# replacement config");
			fs::rename(next, config);
		});
		const auto                                            opened =
		    howdy::native::OpenSecureConfigForRead(*path, geteuid(), {.path = root});
		return Expect(replaced && !opened && opens == 1 + howdy::native::kMaxConfigReopens,
		              "the verified config path stops after the bounded replacement retries");
	}

	auto CheckConfigReplacementDuringVerification(const fs::path &root) -> bool {
		using howdy::native::Syscall;
		using howdy::native::support_testing::Interpose;
		using howdy::native::support_testing::ScopedSyscallFaults;

		const auto config = root / "verify.ini";
		const auto next   = root / "verify.next";
		const auto path   = AbsolutePath::Parse(config.native());
		if (!path ||
		    !Expect(WriteFile(config, "# initial config") && WriteFile(next, "# new config"),
		            "prepare verification race")) {
			return false;
		}
		const ScopedSyscallFaults faults({
		    {
		        .call = Syscall::kFcntl,
		        .kind =
		            Interpose{
		                .before = [&] -> void {
			                fs::rename(next, config);
		                },
		            },
		    },
		});
		const auto                opened =
		    howdy::native::OpenSecureConfigForRead(*path, geteuid(), {.path = root});
		return Expect(opened && faults.Fired() == 1,
		              "replacement during final verification reopens the config");
	}

}  // namespace

auto main() -> int {
	const auto root = fs::absolute("runtime-file-capabilities");
	fs::remove_all(root);
	fs::create_directory(root);
	bool ok = Expect(chmod(root.c_str(), 0700) == 0, "secure validation root");
	ok &= Expect(WriteFile(root / "regular", "data"), "create regular file");
	ok &= Expect(WriteFile(root / "empty", ""), "create empty file");
	ok &= Expect(WriteFile(root / "group-writable", "data") &&
	                 chmod((root / "group-writable").c_str(), 0660) == 0,
	             "create group-writable file");
	ok &= Expect(WriteFile(root / "world-writable", "data") &&
	                 chmod((root / "world-writable").c_str(), 0602) == 0,
	             "create world-writable file");
	ok &= Expect(WriteFile(root / "hard-link", "data"), "create file for hard link");
	fs::create_hard_link(root / "hard-link", root / "extra-link");
	fs::create_directory(root / "directory");
	ok &= Expect(mkfifo((root / "fifo").c_str(), 0600) == 0, "create FIFO");
	ok &= CheckInherited(VerifyInheritedConfigFd, root, true);
	ok &= CheckInherited(VerifyInheritedModelFd, root, false);

	for (const auto name : std::to_array<std::string_view>({
	         "regular",
	         "empty",
	         "group-writable",
	         "world-writable",
	         "directory",
	         "fifo",
	         "hard-link",
	     })) {
		fs::rename(root / name, root / (std::string(name) + ".dat"));
	}
	fs::create_symlink(root / "regular.dat", root / "symlink.dat");
	ok &= CheckPathBasedModel(root);
	ok &= CheckConfigReopenLimit(root);
	ok &= CheckConfigReplacementDuringVerification(root);
	fs::remove_all(root);
	return ok ? 0 : 1;
}
