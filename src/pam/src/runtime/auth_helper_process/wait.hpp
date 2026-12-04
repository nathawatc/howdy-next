#pragma once

#include "runtime/child_process.hpp"

#include <chrono>
#include <cstdint>

namespace howdy::pam::auth_helper_process::internal {

	using HelperDeadline = std::chrono::steady_clock::time_point;

	enum class HelperWaitResult : std::uint8_t {
		kExited,
		kTimedOut,
		// ECHILD: the helper is no longer a child this process can wait for, normally because the
		// PAM application reaped it and took its exit status.
		kReapedElsewhere,
		kWaitError,
	};

	__attribute__((visibility("hidden"))) auto DeadlinePollTimeout(HelperDeadline deadline) -> int;
	// Production always passes a TrackedChild owning its spawn-time pidfd; tests may also pass a
	// PID-only TrackedChild to exercise the confirmed-PID fallback.
	__attribute__((visibility("hidden"))) void
	TerminateAndReapHelperProcess(howdy::pam::runtime::TrackedChild &child) noexcept;
	__attribute__((visibility("hidden"))) auto
	WaitForHelperProcessUntil(howdy::pam::runtime::TrackedChild &child, HelperDeadline deadline,
	                          int *status) noexcept -> HelperWaitResult;

}  // namespace howdy::pam::auth_helper_process::internal
