#pragma once

#include "compare_sandbox/sandbox.hpp"
#include "support/prctl_types.hpp"

#include <string_view>

#include <sys/resource.h>
#include <sys/types.h>

namespace howdy::native::compare_sandbox_internal {

	using RlimitResource = decltype(RLIMIT_CPU);
	using GetrlimitFn    = int (*)(void *context, RlimitResource resource, rlimit *limit);
	using SetrlimitFn    = int (*)(void *context, RlimitResource resource, const rlimit *limit);
	using PrctlFn        = howdy::native::PrctlFn;
	// Stores the first nonzero TracerPid across /proc/self/task/*/status, or 0 when no thread is
	// traced; returns -1 with errno set on failure.
	using FindTracerPidFn = int (*)(void *context, pid_t *tracer_pid);

	struct CompareSandboxDependencies {
		void       *context   = nullptr;
		GetrlimitFn getrlimit = nullptr;
		SetrlimitFn setrlimit = nullptr;
		PrctlFn     prctl     = nullptr;
	};

	struct CompareTracingDependencies {
		void           *context         = nullptr;
		PrctlFn         prctl           = nullptr;
		FindTracerPidFn find_tracer_pid = nullptr;
	};

	[[nodiscard]] auto DisableCompareTracing(const CompareTracingDependencies &dependencies)
	    -> CompareSandboxResult;

	[[nodiscard]] auto ParseTracerPid(std::string_view status, pid_t *tracer_pid) -> bool;

	[[nodiscard]] auto ApplyCompareSandbox(int                               timeout_seconds,
	                                       const CompareSandboxDependencies &dependencies)
	    -> CompareSandboxResult;

}  // namespace howdy::native::compare_sandbox_internal
