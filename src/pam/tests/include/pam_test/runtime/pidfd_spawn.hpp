#pragma once

#include "test_outcome.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <string>

#include <spawn.h>

namespace howdy::test {

	inline auto CheckPidfdSpawn() -> int {
#ifdef HOWDY_HAVE_PIDFD_SPAWN
		// Reach clone3 without launching a program: exec through a regular file must fail.
		std::string           path("/proc/self/exe/invalid");
		std::array<char *, 2> argv{path.data(), nullptr};
		std::array<char *, 1> envp{nullptr};
		int                   pidfd = -1;
		const int             error =
		    pidfd_spawn(&pidfd, path.c_str(), nullptr, nullptr, argv.data(), envp.data());
		if (error == ENOSYS) {
			return Skip("kernel pidfd_spawn support unavailable (ENOSYS)").exit_code;
		}
		return Expect(error == ENOTDIR, "pidfd_spawn probe returned " + std::to_string(error)) ? 0
		                                                                                       : 1;
#else
		return Skip("libc pidfd_spawn and pidfd_getpid unavailable").exit_code;
#endif
	}

}  // namespace howdy::test
