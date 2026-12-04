#pragma once

#include "runtime/child_process.hpp"
#include "runtime/compare_launch.hpp"

#include <chrono>

#include <spawn.h>

namespace howdy::pam::compare_process {

	using SpawnRequest = runtime::SpawnRequest;

	struct Operations {
		void *context                                                                  = nullptr;
		int (*socketpair)(void *, int domain, int type, int protocol, int *socket_fds) = nullptr;
		int (*file_actions_init)(void *, posix_spawn_file_actions_t *)                 = nullptr;
		int (*file_actions_addopen)(void *, posix_spawn_file_actions_t *, int fd, const char *path,
		                            int flags)                                         = nullptr;
		int (*file_actions_adddup2)(void *, posix_spawn_file_actions_t *, int fd,
		                            int new_fd)                                        = nullptr;
		int (*file_actions_addclosefrom)(void *, posix_spawn_file_actions_t *,
		                                 int from_fd)                                  = nullptr;
		int (*file_actions_destroy)(void *, posix_spawn_file_actions_t *)              = nullptr;
		int (*spawn)(const SpawnRequest &)                                             = nullptr;
	};

	[[nodiscard]] __attribute__((visibility("hidden"))) auto ProductionOperations() -> Operations;
	// Spawns compare in descriptor mode: stdin bound to /dev/null, any closed or FD_CLOEXEC
	// stdout/stderr bound to /dev/null (preserving open inheritable stdout/stderr for diagnostics
	// and end_report), the verdict socket at fd 3, the request's config and model at fds 4 and 5
	// (protocol/compare_descriptors.hpp), and nothing above. All three descriptors and stdio
	// actions are required, so a socket or file action that cannot be set up fails the spawn. On
	// success `process->child` owns the child identity and spawn-time pidfd, and
	// `process->verdict_fd` owns the non-blocking PAM end of the verdict socket compare reports its
	// exit code on (protocol/compare_verdict.hpp); the caller passes `*process` to the wait.
	// `process`, the username, and both descriptors are required (EINVAL otherwise). When no pidfd
	// can be taken, the child is stopped and Spawn returns the error.
	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	Spawn(const CompareLaunchRequest &request, SpawnedCompareProcess *process,
	      const Operations &operations) -> int;
	// `process.child` must hold a valid PID and its spawn-time pidfd: without a pidfd the child is
	// stopped by confirmed PID and the wait fails closed. `process.verdict_fd` is read only when
	// the PAM application reaped compare and took the exit status, and without exactly one verdict
	// byte that wait fails closed. A timeout or cancellation stays one when compare is gone by the
	// time this wait ends it, whether this wait or the application reaped it.
	// cancellation_fd is borrowed until return; signal it whenever cancellation becomes true. The
	// callback preserves the initial cancellation/exit race and is not polled.
	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	WaitUntil(SpawnedCompareProcess &process, std::chrono::steady_clock::time_point deadline,
	          void *cancellation_context, CompareCancellationRequestedFn cancellation_requested,
	          int cancellation_fd) -> int;
	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	Wait(void *context, SpawnedCompareProcess &process,
	     std::chrono::steady_clock::time_point deadline, void *cancellation_context,
	     CompareCancellationRequestedFn cancellation_requested, int cancellation_fd) -> int;
	__attribute__((visibility("hidden"))) void CancelAndReap(runtime::TrackedChild &child) noexcept;

}  // namespace howdy::pam::compare_process
