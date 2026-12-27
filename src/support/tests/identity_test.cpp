#include "base/absolute_path.hpp"
#include "support/child_process.hpp"
#include "support/passwd_lookup.hpp"
#include "support/privilege_drop.hpp"
#include "support_testing/forge_capability.hpp"
#include "test_outcome.hpp"
#include "test_support.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <stdlib.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/wait.h>

namespace {

	using howdy::native::support_testing::InvokingUserTestAccess;
	using howdy::test::Expect;

	auto RejectInvalidIdentities() -> bool {
		using howdy::native::DropPrivilegesPermanently;
		using howdy::native::IdentityErrorKind;

		struct InvalidIdentityCase {
			uid_t       uid;
			gid_t       gid;
			std::string name;
			const char *label;
		};

		const auto invalid_cases = std::to_array<InvalidIdentityCase>({
		    {.uid = 0, .gid = 1000, .name = "root", .label = "root uid"},
		    {.uid = static_cast<uid_t>(-1), .gid = 1000, .name = "user", .label = "invalid uid"},
		    {.uid = 1000, .gid = static_cast<gid_t>(-1), .name = "user", .label = "invalid gid"},
		    {.uid = 1000, .gid = 1000, .name = "", .label = "empty username"},
		    {
		        .uid   = 1000,
		        .gid   = 1000,
		        .name  = std::string("us\0er", 5),
		        .label = "embedded NUL username",
		    },
		});
		bool       ok            = true;
		for (const auto &entry : invalid_cases) {
			const auto invalid = InvokingUserTestAccess::ForgeForTest(
			    {.uid = entry.uid, .gid = entry.gid, .name = entry.name});
			const auto denied = DropPrivilegesPermanently(invalid);
			ok &= Expect(!denied && denied.error().kind == IdentityErrorKind::kInvalidIdentity,
			             std::string("DropPrivilegesPermanently rejects ") + entry.label);
		}

		return ok;
	}

	auto RejectUnelevatedAssumption() -> bool {
		const auto user = InvokingUserTestAccess::ForgeForTest(
		    {.uid = geteuid(), .gid = getegid(), .name = "nobody"});
		const auto denied = howdy::native::AssumeEffectiveIdentity(user);
		return Expect(!denied &&
		                  denied.error().kind == howdy::native::IdentityErrorKind::kInvalidIdentity,
		              "unelevated caller cannot assume another effective identity");
	}

	auto ExerciseRootIdentity() -> bool {
		using howdy::native::AssumeEffectiveIdentity;
		using howdy::native::ChildStatus;
		using howdy::native::DropPrivilegesPermanently;

		bool ok     = true;
		auto passwd = howdy::native::LookupPasswdByName("nobody");
		if (!passwd || passwd->uid == 0) {
			return false;
		}
		const auto user = InvokingUserTestAccess::ForgeForTest(std::move(*passwd));
		{
			auto temporary = AssumeEffectiveIdentity(user);
			if (!temporary) {
				return false;
			}
			ok &= Expect(geteuid() == user.Uid() && getegid() == user.Gid(),
			             "effective credentials changed");
			ok &= Expect(temporary->Restore().has_value() && geteuid() == 0,
			             "effective credentials restored");
		}

		auto       proof   = DropPrivilegesPermanently(user);
		const auto program = howdy::native::AbsolutePath::Parse("/bin/sh");
		if (!proof || !program) {
			return false;
		}
		const std::array arguments{std::string("sh"), std::string("-c"), std::string("exit 23")};
		const auto       child =
		    howdy::native::RunChildAsUser(*proof, {.program = &*program, .arguments = arguments});
		ok &= Expect(child.status == ChildStatus::kExited && child.code == 23,
		             "permanent proof can run an unelevated child and read its exit code");
		const auto moved = std::move(*proof);
		ok &= Expect(moved.Check() && !proof->Check(), "moving the proof revokes its source");
		return ok;
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	auto exercise = RejectInvalidIdentities;
	if (argc == 2) {
		const std::string_view mode(std::span(argv, 2U).back());
		if (mode == "--root") {
			if (geteuid() != 0) {
				return howdy::test::Skip("changing and dropping credentials requires root")
				    .exit_code;
			}
			exercise = ExerciseRootIdentity;
		} else if (mode == "--nonroot") {
			if (geteuid() == 0) {
				return howdy::test::Skip("denied identity assumption requires a non-root user")
				    .exit_code;
			}
			exercise = RejectUnelevatedAssumption;
		} else {
			return EXIT_FAILURE;
		}
	} else if (argc != 1) {
		return EXIT_FAILURE;
	}
	const pid_t child = fork();
	if (child == 0) {
		_exit(exercise() ? EXIT_SUCCESS : EXIT_FAILURE);
	}
	int status = 0;
	return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) &&
	               WEXITSTATUS(status) == EXIT_SUCCESS
	           ? EXIT_SUCCESS
			   : EXIT_FAILURE;
}
