#include "base/absolute_path.hpp"
#include "support/child_process.hpp"
#include "support/passwd_lookup.hpp"
#include "support/privilege_drop.hpp"
#include "support_testing/forge_capability.hpp"
#include "test_support.hpp"

#include <array>
#include <string>
#include <utility>

#include <stdlib.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/wait.h>

namespace {

	using howdy::native::support_testing::InvokingUserTestAccess;
	using howdy::test::Expect;

	auto ExerciseIdentity() -> bool {
		using howdy::native::AssumeEffectiveIdentity;
		using howdy::native::ChildStatus;
		using howdy::native::DropPrivilegesPermanently;
		using howdy::native::IdentityErrorKind;

		const auto invalid = InvokingUserTestAccess::ForgeForTest({});
		const auto denied  = DropPrivilegesPermanently(invalid);
		bool ok = Expect(!denied && denied.error().kind == IdentityErrorKind::kInvalidIdentity,
		                 "root or incomplete identity cannot yield a drop proof");

		if (geteuid() != 0) {
			const auto user = InvokingUserTestAccess::ForgeForTest(
			    {.uid = geteuid(), .gid = getegid(), .name = "nobody"});
			const auto denied_assume = AssumeEffectiveIdentity(user);
			return Expect(!denied_assume &&
			                  denied_assume.error().kind == IdentityErrorKind::kInvalidIdentity,
			              "unelevated caller cannot assume another effective identity") &&
			       ok;
		}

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

auto main() -> int {
	const pid_t child = fork();
	if (child == 0) {
		_exit(ExerciseIdentity() ? EXIT_SUCCESS : EXIT_FAILURE);
	}
	int status = 0;
	return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) &&
	               WEXITSTATUS(status) == EXIT_SUCCESS
	           ? EXIT_SUCCESS
			   : EXIT_FAILURE;
}
