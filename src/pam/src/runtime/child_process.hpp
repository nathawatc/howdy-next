#pragma once

#include "base/strong_types.hpp"
#include "support/scoped_fd.hpp"

// clang-format off
// Declare pid_t from <sys/types.h> before <chrono>/<spawn.h> can declare it in <time.h>/<sched.h>.
#include <sys/types.h>
// clang-format on

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>

#include <spawn.h>

namespace howdy::pam::runtime {

	enum class ChildState : std::uint8_t {
		kRunning,
		kReaped,
		kError,
	};

	// Returns a close-on-exec pidfd above STDERR_FILENO or an invalid ScopedFd with errno set.
	// After posix_spawn, open it immediately. Unlike pidfd_spawn, this cannot exclude a host
	// reap and PID reuse before the open. A pidfd wait detects a non-child, but not another
	// child of the same host (INV-PAM-CHILD-001).
	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	OpenChildPidfd(pid_t child_pid) noexcept -> howdy::native::ScopedFd;

	// Prefer the owned pidfd. ECHILD on wait or ESRCH on signal ends tracking. Only EINVAL
	// from waitid(P_PIDFD) disables pidfd waits (Linux 5.3). Other wait errors propagate.
	// After another pidfd signal error, SignalByPid requires a positive PID and a non-reaping
	// check that the child is running. WithoutPidfd uses these PID paths from the start.
	// A PID check cannot distinguish a replacement child of the host, and the host can reap
	// between the check and kill (INV-PAM-CHILD-001).
	//
	// If neither a pidfd wait nor a positive PID is available, treat the child as reaped
	// elsewhere. Without a positive PID, preserve pidfd signal errors other than ESRCH.
	class TrackedChild {
	public:
		TrackedChild() noexcept = default;
		TrackedChild(pid_t pid, howdy::native::ScopedFd pidfd) noexcept;

		[[nodiscard]] static auto WithoutPidfd(pid_t pid) noexcept -> TrackedChild {
			return {pid, {}};
		}

		TrackedChild(const TrackedChild &)                     = delete;
		auto operator=(const TrackedChild &) -> TrackedChild & = delete;
		TrackedChild(TrackedChild &&other) noexcept;
		auto operator=(TrackedChild &&other) noexcept -> TrackedChild &;
		~TrackedChild() = default;

		[[nodiscard]] auto Valid() const noexcept -> bool {
			return pid_ > 0 || pidfd_.Valid();
		}

		[[nodiscard]] auto HasPid() const noexcept -> bool {
			return pid_ > 0;
		}

		[[nodiscard]] auto HasPidfd() const noexcept -> bool {
			return pidfd_.Valid();
		}

		[[nodiscard]] auto Pid() const noexcept -> pid_t {
			return pid_;
		}

		// Borrowed descriptor for thin syscall wrappers (such as ppoll); owned by this object.
		[[nodiscard]] auto Pidfd() const noexcept -> int {
			return pidfd_.Get();
		}

		void Reset() noexcept;

		// Reaps the child, waiting for it to exit when `block` is set. `status` receives a
		// wait(2)-style status once reaped. kError leaves errno set; ECHILD means the child was
		// reaped elsewhere.
		[[nodiscard]] auto Wait(bool block, int *status) noexcept -> ChildState;

		// Zero when the signal was sent or the child has exited and awaits its reap; ECHILD when
		// the child was reaped elsewhere; otherwise the errno of the attempt that decided the
		// failure. After any failure, do not block on the child.
		[[nodiscard]] auto Signal(int signal) noexcept -> int;

		// Returns once the child has exited or `timeout` has passed, without reaping it; true when
		// it saw the exit. Polls the pidfd, so it wakes as soon as the child exits.
		[[nodiscard]] auto AwaitExit(std::chrono::milliseconds timeout) noexcept -> bool;

		// True once a wait or signal showed the child was reaped elsewhere (ECHILD or ESRCH).
		[[nodiscard]] auto WasReapedElsewhere() const noexcept -> bool {
			return reaped_elsewhere_;
		}

	private:
		[[nodiscard]] auto SignalByPid(int signal) noexcept -> int;
		[[nodiscard]] auto ReapedElsewhere() noexcept -> int;

		pid_t                   pid_ = -1;
		howdy::native::ScopedFd pidfd_;
		bool                    pidfd_wait_usable_ = false;
		bool                    reaped_elsewhere_  = false;
	};

	// Stops a child that may still be running: SIGKILL, then a blocking reap only when the signal
	// was delivered, otherwise a single non-blocking attempt, so it never blocks on a child it
	// could not signal. Returns the reaped status, or nullopt when the child was reaped elsewhere
	// or could not be reaped.
	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	KillAndReap(TrackedChild &child) noexcept -> std::optional<int>;

	// Whether an OpenChildPidfd error for a child just spawned means the child is already gone:
	// ESRCH (no such PID), ECHILD (the PID no longer names our child), or EINVAL, which
	// pidfd_open returns for a PID still allocated but with no process left, as while the kernel
	// releases one the application reaped (older kernels; newer ones report ESRCH). With a PID
	// above 0 and no flags, pidfd_open has no other cause for EINVAL.
	[[nodiscard]] constexpr auto PidfdErrorMeansChildGone(int open_error) noexcept -> bool {
		return open_error == ESRCH || open_error == ECHILD || open_error == EINVAL;
	}

	// For a child just spawned when OpenChildPidfd failed with `open_error`. When that means the
	// child is gone (PidfdErrorMeansChildGone), its PID may name another process, so nothing is
	// touched; any other error leaves the child ours, and it is stopped and reaped by PID.
	__attribute__((visibility("hidden"))) void
	StopChildWithoutPidfd(pid_t child_pid, howdy::native::ErrorNumber open_error) noexcept;

	struct SpawnRequest {
		void  *context   = nullptr;
		pid_t *child_pid = nullptr;
		// Set to the child's pidfd when the spawn took one with the child (pidfd_spawn); left at
		// -1 otherwise, and the caller takes it after the spawn.
		int                              *child_pidfd = nullptr;
		const char                       *path        = nullptr;
		const posix_spawn_file_actions_t *actions     = nullptr;
		std::span<char *const>            argv;
		std::span<char *const>            envp;
	};

	struct SpawnArguments {
		const char                       *path    = nullptr;
		const posix_spawn_file_actions_t *actions = nullptr;
		char *const                      *argv    = nullptr;
		char *const                      *envp    = nullptr;
	};

	// Spawns `path` and returns 0, or the error from pidfd_spawn, pidfd_getpid or posix_spawn,
	// whichever failed. Where the C library has pidfd_spawn (glibc 2.39), the kernel has clone3
	// (Linux 5.3) and pidfd_getpid works here, the child's pidfd comes from the same call, so no
	// reap by the PAM application can come between the two: `*pidfd` is close-on-exec and above
	// STDERR_FILENO, and `*pid` is the child's PID, or -1 when the child had already exited and
	// been reaped elsewhere by the time the PID was read (ESRCH); any other failure to read the PID
	// stops the child and fails the spawn. A pidfd_open failure for this process leaves the probe
	// inconclusive and pidfd_spawn is still tried, since the fallback needs pidfd_open too.
	// Otherwise (an older glibc, a pidfd_getpid that fails for this process, or ENOSYS from a
	// kernel or filter without clone3) the child comes from posix_spawn, `*pidfd` stays -1, and
	// the caller takes it with TakeSpawnedChildPidfd.
	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	SpawnChild(pid_t *pid, int *pidfd, const SpawnArguments &arguments) noexcept -> int;

	// Takes the pidfd for a child just spawned. On failure returns an invalid ScopedFd, stores
	// the error (never 0) in `*error`, and stops the child when that error leaves it ours.
	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	TakeSpawnedChildPidfd(pid_t child_pid, int *error) noexcept -> howdy::native::ScopedFd;

}  // namespace howdy::pam::runtime
