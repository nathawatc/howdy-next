#pragma once

#include "runtime/child_process.hpp"
#include "support/scoped_fd.hpp"

#include <string>

namespace howdy::pam {
	using CompareCancellationRequestedFn = bool (*)(void *context);

	// Compare runs in descriptor mode (protocol/compare_descriptors.hpp). The descriptors are
	// borrowed from the runtime session, which keeps them open until the authentication ends.
	struct CompareLaunchRequest {
		std::string username;
		int         config_fd = -1;
		int         model_fd  = -1;
	};

	// Owned compare child process and its PAM-side verdict socket (protocol/compare_verdict.hpp).
	// Move-only so child identity, spawn-time pidfd ownership, reap state, and verdict descriptor
	// stay coupled across spawn, wait, and cancellation boundaries.
	struct SpawnedCompareProcess {
		runtime::TrackedChild   child;
		howdy::native::ScopedFd verdict_fd;
	};

}  // namespace howdy::pam
