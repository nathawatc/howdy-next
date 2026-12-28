#include "cli_test/config_cli_test_support.hpp"
#include "test_outcome.hpp"

#include <span>
#include <string_view>

#include <unistd.h>

#include <sys/types.h>

extern "C" auto real_initgroups(const char *user, gid_t group) -> int asm("__real_initgroups");
extern "C" auto wrap_initgroups(const char *user, gid_t group) -> int asm("__wrap_initgroups");

extern "C" auto wrap_initgroups(const char *user, gid_t group) -> int {
	// Unprivileged tests cannot call initgroups even when target identity is unchanged.
	if (group == getgid()) {
		return 0;
	}
	return real_initgroups(user, group);
}

auto main(int argc, char **argv) -> int {
	namespace test = howdy::test::config_cli;
	if (argc == 1) {
		bool ok = test::RunConfigCliCallbackExceptionTest();
		ok &= test::RunConfigCliIntegrationTests();
		ok &= test::RunConfigCliWorkflowTests();
		return ok ? 0 : 1;
	}
	if (argc != 2) {
		return 1;
	}
	const std::string_view mode(std::span(argv, 2U).back());
	if (mode == "--editor-signals") {
		if (geteuid() == 0) {
			return howdy::test::Skip("an unelevated editor cannot signal a root parent").exit_code;
		}
		return test::RunEditorSignalTest() ? 0 : 1;
	}
	if (mode == "--permissions") {
		if (geteuid() == 0) {
			return howdy::test::Skip("unreadable edited config requires a non-root user").exit_code;
		}
		return test::RunUnreadableEditTest() ? 0 : 1;
	}
	if (mode == "--owner-change") {
		if (geteuid() != 0) {
			return howdy::test::Skip("handing an edited config to another UID requires root")
			    .exit_code;
		}
		return test::RunEditorOwnerChangeTest() ? 0 : 1;
	}
	return 1;
}
