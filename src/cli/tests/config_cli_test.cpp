#include "cli_test/config_cli_test_support.hpp"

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

auto main() -> int {
	using howdy::test::config_cli::RunConfigCliCallbackExceptionTest;
	using howdy::test::config_cli::RunConfigCliIntegrationTests;
	using howdy::test::config_cli::RunConfigCliWorkflowTests;

	bool ok = true;
	ok &= RunConfigCliCallbackExceptionTest();
	ok &= RunConfigCliIntegrationTests();
	ok &= RunConfigCliWorkflowTests();
	return ok ? 0 : 1;
}
