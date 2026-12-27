#include "pam_test/runtime/compare_process_test_support.hpp"
#include "pam_test/support/process_test_support.hpp"
#include "protocol/compare_exit.hpp"
#include "protocol/compare_verdict.hpp"
#include "runtime/auth_helper_process/wait.hpp"
#include "runtime/child_process.hpp"
#include "runtime/compare_launch.hpp"
#include "runtime/compare_process.hpp"
#include "support/eintr.hpp"
#include "support/process_status.hpp"
#include "support/scoped_fd.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <limits>
#include <string>
#include <utility>

#include <fcntl.h>
#include <signal.h>  // IWYU pragma: keep
#include <stdlib.h>
#include <unistd.h>

#include <sys/poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>

namespace {
	using howdy::test::Expect;
	using howdy::test::ScopedFd;
	using howdy::test::process::ChildReaped;
	using howdy::test::process::ScopedSigchldAction;
	using howdy::test::process::SpawnBlockedChild;
	using howdy::test::process::SpawnExitingChild;
	using howdy::test::process::SpawnSigtermIgnoringChild;

	auto AlwaysCancelCompare(void *context) -> bool {
		(void)context;
		return true;
	}

	struct TerminalBoundaryChild {
		pid_t child_pid              = -1;
		int   release_fd             = -1;
		bool  cancellation_requested = false;
		bool  child_exit_observed    = false;
	};

	auto SpawnTerminalBoundaryChild(int *release_fd) -> pid_t {
		std::array<int, 2> release_pipe = {-1, -1};
		if (pipe2(release_pipe.data(), O_CLOEXEC) != 0) {
			return -1;
		}

		const pid_t child_pid = fork();
		if (child_pid < 0) {
			(void)close(release_pipe.at(0));
			(void)close(release_pipe.at(1));
			return -1;
		}
		if (child_pid == 0) {
			(void)close(release_pipe.at(1));
			char          release     = '\0';
			const ssize_t read_result = howdy::native::RetryOnEintr([&] -> ssize_t {
				return read(release_pipe.at(0), &release, sizeof(release));
			});
			(void)close(release_pipe.at(0));
			_exit(read_result == 1 && release == '1' ? EXIT_SUCCESS : EXIT_FAILURE);
		}

		(void)close(release_pipe.at(0));
		*release_fd = release_pipe.at(1);
		return child_pid;
	}

	auto WaitForChildExit(pid_t child_pid) -> bool {
		siginfo_t info{};
		while (waitid(P_PID, static_cast<id_t>(child_pid), &info, WEXITED | WNOWAIT) < 0) {
			if (errno != EINTR) {
				return false;
			}
		}
		return info.si_pid == child_pid && info.si_code == CLD_EXITED &&
		       info.si_status == EXIT_SUCCESS;
	}

	auto ReleaseTerminalBoundaryChild(void *context) -> bool {
		auto         &boundary     = *static_cast<TerminalBoundaryChild *>(context);
		const char    release      = '1';
		const ssize_t write_result = howdy::native::RetryOnEintr([&] -> ssize_t {
			return write(boundary.release_fd, &release, sizeof(release));
		});
		if (write_result != 1) {
			return boundary.cancellation_requested;
		}

		boundary.child_exit_observed = WaitForChildExit(boundary.child_pid);
		return boundary.cancellation_requested;
	}

	auto ExpectTerminalOutcomePreserved(bool cancellation) -> bool {
		const std::string outcome = cancellation ? "cancellation" : "timeout";
		bool              ok      = true;

		int         release_pipe_fd = -1;
		const pid_t child_pid       = SpawnTerminalBoundaryChild(&release_pipe_fd);
		ScopedFd    release_fd(release_pipe_fd);
		ok &= Expect(child_pid > 0, outcome + " boundary spawns child");
		if (child_pid <= 0) {
			return false;
		}

		TerminalBoundaryChild boundary{
		    .child_pid              = child_pid,
		    .release_fd             = release_fd.Get(),
		    .cancellation_requested = cancellation,
		};
		const auto deadline = cancellation
		                          ? std::chrono::steady_clock::now() + std::chrono::seconds(1)
		                          : std::chrono::steady_clock::now();
		const int  status   = howdy::test::prompt_coordinator::WaitUntilForTestChild(
		    child_pid, deadline, &boundary, ReleaseTerminalBoundaryChild, -1);
		const auto expected_exit   = cancellation ? howdy::native::CompareExit::kAbort
		                                          : howdy::native::CompareExit::kTimeoutReached;
		const int  expected_status = howdy::native::EncodeWaitExitStatus(expected_exit);
		ok &= Expect(boundary.child_exit_observed,
		             outcome + " boundary observes child exit before cleanup wait");
		ok &= Expect(WIFEXITED(status) && status == expected_status,
		             outcome + " preserves terminal outcome after child exit");
		ok &= Expect(ChildReaped(child_pid), outcome + " boundary reaps child");
		return ok;
	}

	// A PAM application that reaps children itself can take the compare child first. The wait
	// must then fail closed without signalling: the PID no longer belongs to compare.
	auto ExpectReapedElsewhereFailsClosed() -> bool {
		bool        ok        = true;
		const pid_t child_pid = SpawnExitingChild(0);
		ok &= Expect(child_pid > 0, "spawns child that the application reaps");
		if (child_pid <= 0) {
			return false;
		}
		int status = 0;
		ok &= Expect(howdy::native::RetryOnEintr([&] -> pid_t {
			             return waitpid(child_pid, &status, 0);
		             }) == child_pid,
		             "application reaps the child first");
		const int result = howdy::test::prompt_coordinator::WaitUntilForTestChild(
		    child_pid, std::chrono::steady_clock::now() + std::chrono::seconds(1), nullptr, nullptr,
		    -1);
		const auto abort_code = static_cast<int>(howdy::native::CompareExit::kAbort);
		ok &= Expect(WIFEXITED(result) && WEXITSTATUS(result) == abort_code,
		             "wait on a child reaped elsewhere returns abort, not its success status");
		return ok;
	}

	// Starts a blocked grandchild and reaps its parent, leaving a live process that is not our
	// child. `alive_fd` reaches end of file once that process dies.
	auto SpawnUnrelatedProcess(howdy::native::ScopedFd &alive_fd) -> pid_t {
		std::array<int, 2> alive_pipe = {-1, -1};
		std::array<int, 2> pid_pipe   = {-1, -1};
		if (pipe2(alive_pipe.data(), O_CLOEXEC) != 0) {
			return -1;
		}
		howdy::native::ScopedFd alive_read(alive_pipe.at(0));
		howdy::native::ScopedFd alive_write(alive_pipe.at(1));
		if (pipe2(pid_pipe.data(), O_CLOEXEC) != 0) {
			return -1;
		}
		howdy::native::ScopedFd pid_read(pid_pipe.at(0));
		howdy::native::ScopedFd pid_write(pid_pipe.at(1));

		const pid_t parent = fork();
		if (parent == 0) {
			const pid_t grandchild = fork();
			if (grandchild == 0) {
				pid_write.Reset();
				// Holds the write end of the alive pipe until it dies.
				while (true) {
					pause();
				}
			}
			const ssize_t written = write(pid_write.Get(), &grandchild, sizeof(grandchild));
			_exit(grandchild > 0 && std::cmp_equal(written, sizeof(grandchild)) ? EXIT_SUCCESS
			                                                                    : EXIT_FAILURE);
		}
		alive_write.Reset();
		pid_write.Reset();
		if (parent < 0) {
			return -1;
		}

		pid_t         grandchild = -1;
		const ssize_t read_size  = howdy::native::RetryOnEintr([&] -> ssize_t {
			return read(pid_read.Get(), &grandchild, sizeof(grandchild));
		});
		int           status     = 0;
		const bool    reaped     = howdy::test::process::ReapTestChild(parent, &status) &&
		                           WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS;
		if (!std::cmp_equal(read_size, sizeof(grandchild)) || grandchild <= 0) {
			return -1;
		}
		if (!reaped) {
			(void)kill(grandchild, SIGKILL);
			return -1;
		}
		alive_fd = std::move(alive_read);
		return grandchild;
	}

	// The helper paths share the same rule: a helper the application reaped is reported as reaped
	// elsewhere, never as success, and the terminate path reaps one that is still running.
	auto ExpectHelperTrackedThroughPidfd() -> bool {
		using howdy::pam::auth_helper_process::internal::HelperWaitResult;
		using howdy::pam::auth_helper_process::internal::TerminateAndReapHelperProcess;
		using howdy::pam::auth_helper_process::internal::WaitForHelperProcessUntil;
		using howdy::pam::runtime::TrackedChild;
		bool ok = true;

		const pid_t reaped_child = SpawnExitingChild(0);
		ok &= Expect(reaped_child > 0, "spawns helper that the application reaps");
		if (reaped_child > 0) {
			int status = 0;
			ok &= Expect(howdy::native::RetryOnEintr([&] -> pid_t {
				             return waitpid(reaped_child, &status, 0);
			             }) == reaped_child,
			             "application reaps the helper first");
			auto reaped = TrackedChild::WithoutPidfd(reaped_child);
			TerminateAndReapHelperProcess(reaped);
			int        wait_status = 0;
			const auto waited      = WaitForHelperProcessUntil(
			    reaped, std::chrono::steady_clock::now() + std::chrono::seconds(1), &wait_status);
			ok &=
			    Expect(waited == HelperWaitResult::kReapedElsewhere && reaped.WasReapedElsewhere(),
				       "waiting on a helper reaped elsewhere reports that, not success");
		}

		// A live process that is not our child holds the PID, as after the application reaps
		// the helper and the PID is reused: terminating must leave it untouched.
		howdy::native::ScopedFd alive_fd;
		const pid_t             reused_pid = SpawnUnrelatedProcess(alive_fd);
		ok &= Expect(reused_pid > 0, "spawns live process that is not our child");
		if (reused_pid > 0) {
			auto unrelated = TrackedChild::WithoutPidfd(reused_pid);
			TerminateAndReapHelperProcess(unrelated);
			pollfd alive = {.fd = alive_fd.Get(), .events = POLLIN, .revents = 0};
			ok &= Expect(poll(&alive, 1, 100) == 0,
			             "terminating a helper never signals a reused PID");
			(void)kill(reused_pid, SIGKILL);
		}

		const pid_t stuck_child = SpawnSigtermIgnoringChild();
		ok &= Expect(stuck_child > 0, "spawns SIGTERM-resistant helper");
		if (stuck_child > 0) {
			int        status = 0;
			auto       stuck  = TrackedChild::WithoutPidfd(stuck_child);
			const auto waited =
			    WaitForHelperProcessUntil(stuck, std::chrono::steady_clock::now(), &status);
			ok &= Expect(waited == HelperWaitResult::kTimedOut, "helper deadline reports timeout");
			ok &= Expect(ChildReaped(stuck_child), "helper deadline kills and reaps the helper");
		}

		// The grace wait returns as soon as the helper exits, even with a stale EINTR in errno
		// from an earlier, retried call.
		const pid_t polite_child = SpawnBlockedChild();
		ok &= Expect(polite_child > 0, "spawns helper that exits on SIGTERM");
		if (polite_child > 0) {
			TrackedChild polite(polite_child, howdy::pam::runtime::OpenChildPidfd(polite_child));
			errno            = EINTR;
			const auto start = std::chrono::steady_clock::now();
			TerminateAndReapHelperProcess(polite);
			const auto elapsed = std::chrono::steady_clock::now() - start;
			ok &= Expect(ChildReaped(polite_child), "helper terminated by SIGTERM is reaped");
			ok &= Expect(elapsed < std::chrono::milliseconds(300),
			             "helper grace wait ends when the helper exits");
		}

		const pid_t exiting_child = SpawnExitingChild(5);
		ok &= Expect(exiting_child > 0, "spawns exiting helper");
		if (exiting_child > 0) {
			int        status  = 0;
			auto       exiting = TrackedChild::WithoutPidfd(exiting_child);
			const auto waited  = WaitForHelperProcessUntil(
			    exiting, std::chrono::steady_clock::now() + std::chrono::seconds(5), &status);
			ok &= Expect(waited == HelperWaitResult::kExited && WIFEXITED(status) &&
			                 WEXITSTATUS(status) == 5,
			             "helper wait preserves exit status through the pidfd");
		}
		return ok;
	}

	auto ExpectSignalledChildStatus() -> bool {
		bool        ok        = true;
		const pid_t child_pid = SpawnBlockedChild();
		ok &= Expect(child_pid > 0, "spawns child to kill");
		if (child_pid <= 0) {
			return false;
		}
		ok &= Expect(kill(child_pid, SIGKILL) == 0, "kills compare child externally");
		const int status = howdy::test::prompt_coordinator::WaitUntilForTestChild(
		    child_pid, std::chrono::steady_clock::now() + std::chrono::seconds(5), nullptr, nullptr,
		    -1);
		ok &= Expect(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL,
		             "compare wait reports the terminating signal");
		ok &= Expect(ChildReaped(child_pid), "signalled compare child is reaped");
		return ok;
	}

	using SignalAction = struct sigaction;

	auto CurrentSigchldAction() -> SignalAction {
		SignalAction action{};
		(void)sigaction(SIGCHLD, nullptr, &action);
		return action;
	}

	// A compare stand-in: waits for the gate, writes `verdict` (unless negative) to its verdict
	// socket, then exits with `exit_code`. The gate lets the test take the pidfd before the child
	// can exit and, under SIG_IGN, be reaped by the kernel.
	struct VerdictChild {
		howdy::pam::SpawnedCompareProcess process;
		howdy::native::ScopedFd           gate_write;
	};

	// `reports` records of `record_bytes` bytes each, every byte `verdict`.
	// NOLINTBEGIN(bugprone-easily-swappable-parameters)
	auto StartVerdictChild(int verdict, int exit_code, int reports = 1,
	                       std::size_t record_bytes = 1) -> VerdictChild {
		// NOLINTEND(bugprone-easily-swappable-parameters)
		std::array<int, 2> gate{-1, -1};
		std::array<int, 2> verdict_socket{-1, -1};
		VerdictChild       child;
		if (pipe2(gate.data(), O_CLOEXEC) != 0) {
			return child;
		}
		if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0,
		               verdict_socket.data()) != 0) {
			(void)close(gate.at(0));
			(void)close(gate.at(1));
			return child;
		}
		const pid_t pid = fork();
		if (pid == 0) {
			char go = '\0';
			if (close(gate.at(1)) != 0 || read(gate.at(0), &go, 1) != 1 || go != '1') {
				_exit(EXIT_FAILURE);
			}
			if (verdict >= 0) {
				const std::array<unsigned char, 2> record{
				    static_cast<unsigned char>(verdict),
				    static_cast<unsigned char>(verdict),
				};
				for (int report = 0; report < reports; ++report) {
					if (write(verdict_socket.at(1), record.data(), record_bytes) !=
					    static_cast<ssize_t>(record_bytes)) {
						_exit(EXIT_FAILURE);
					}
				}
			}
			_exit(exit_code);
		}
		(void)close(gate.at(0));
		(void)close(verdict_socket.at(1));
		child.gate_write.Reset(gate.at(1));
		child.process.verdict_fd.Reset(verdict_socket.at(0));
		if (pid > 0) {
			child.process.child =
			    howdy::pam::runtime::TrackedChild(pid, howdy::pam::runtime::OpenChildPidfd(pid));
		}
		return child;
	}

	auto RunVerdictChild(VerdictChild &child) -> int {
		const char go = '1';
		if (write(child.gate_write.Get(), &go, 1) != 1) {
			return -1;
		}
		return howdy::pam::compare_process::WaitUntil(
		    child.process, std::chrono::steady_clock::now() + std::chrono::seconds(2), nullptr,
		    nullptr, -1);
	}

	// With SIGCHLD ignored the kernel reaps compare on exit and its exit status is gone; the
	// verdict it wrote stands in, with no change to the application's SIGCHLD action.
	auto ExpectVerdictWhenReapedElsewhere() -> bool {
		using howdy::native::CompareExit;
		const auto encode = [](CompareExit exit) -> int {
			return howdy::native::EncodeWaitExitStatus(exit);
		};
		bool ok = true;
		{
			const ScopedSigchldAction ignored(SIG_IGN, 0);
			ok &= Expect(ignored.Valid(), "verdict test ignores SIGCHLD");
			for (const auto verdict : {CompareExit::kSuccess, CompareExit::kTooDark}) {
				auto child =
				    StartVerdictChild(static_cast<int>(verdict), static_cast<int>(verdict));
				ok &= Expect(child.process.child.HasPidfd(), "verdict child has a pidfd");
				ok &= Expect(RunVerdictChild(child) == encode(verdict),
				             "compare reaped by the kernel reports through its verdict");
			}
			auto silent = StartVerdictChild(-1, static_cast<int>(CompareExit::kSuccess));
			ok &= Expect(silent.process.child.HasPidfd(), "silent child has a pidfd");
			ok &= Expect(RunVerdictChild(silent) == encode(CompareExit::kAbort),
			             "compare reaped without a verdict fails closed");
			auto twice = StartVerdictChild(static_cast<int>(CompareExit::kSuccess),
			                               static_cast<int>(CompareExit::kSuccess), 2);
			ok &= Expect(twice.process.child.HasPidfd(), "double-report child has a pidfd");
			ok &= Expect(RunVerdictChild(twice) == encode(CompareExit::kAbort),
			             "more than one reported result fails closed");
			auto longer = StartVerdictChild(static_cast<int>(CompareExit::kSuccess),
			                                static_cast<int>(CompareExit::kSuccess), 1, 2);
			ok &= Expect(longer.process.child.HasPidfd(), "long-record child has a pidfd");
			ok &= Expect(RunVerdictChild(longer) == encode(CompareExit::kAbort),
			             "a result record longer than one byte fails closed");
			// A timeout stays a timeout when the kernel reaps compare after the wait's SIGTERM.
			const pid_t                       blocked = SpawnBlockedChild();
			howdy::pam::SpawnedCompareProcess blocked_process{
			    .child = howdy::pam::runtime::TrackedChild(
			        blocked, howdy::pam::runtime::OpenChildPidfd(blocked)),
			};
			ok &= Expect(blocked > 0 && blocked_process.child.HasPidfd(),
			             "blocked child has a pidfd");
			const int timed_out = howdy::pam::compare_process::WaitUntil(
			    blocked_process, std::chrono::steady_clock::now() + std::chrono::milliseconds(40),
			    nullptr, nullptr, -1);
			ok &= Expect(timed_out == encode(CompareExit::kTimeoutReached),
			             "a timeout survives the kernel reaping compare");
			ok &= Expect(CurrentSigchldAction().sa_handler == SIG_IGN,
			             "the compare wait leaves the application's SIGCHLD action alone");
		}
		auto reaped = StartVerdictChild(static_cast<int>(CompareExit::kSuccess),
		                                static_cast<int>(CompareExit::kTooDark));
		ok &= Expect(reaped.process.child.HasPidfd(), "exit-status child has a pidfd");
		ok &= Expect(RunVerdictChild(reaped) == encode(CompareExit::kTooDark) &&
		                 ChildReaped(reaped.process.child.Pid()),
		             "an available exit status decides over the verdict");
		return ok;
	}

	// Spawn hands back PAM's end of a verdict socket whose other end only the child holds.
	auto SpawnVerdictWriter(const howdy::pam::compare_process::SpawnRequest &request) -> int {
		auto &capture =
		    *static_cast<howdy::test::prompt_coordinator::PosixSpawnCapture *>(request.context);
		const pid_t child_pid = fork();
		if (child_pid < 0) {
			return errno;
		}
		if (child_pid == 0) {
			char go = '\0';
			// Spawn takes the pidfd before the gate opens, so the kernel cannot reap the child
			// first.
			if (read(capture.spawn_gate_fd, &go, 1) != 1) {
				_exit(EXIT_FAILURE);
			}
			const auto byte    = static_cast<unsigned char>(howdy::native::CompareExit::kTooDark);
			const auto verdict = howdy::test::prompt_coordinator::Dup2SourceFor(
			    capture, howdy::native::compare_verdict::kFd);
			_exit(verdict.has_value() && write(*verdict, &byte, 1) == 1 ? EXIT_SUCCESS
			                                                            : EXIT_FAILURE);
		}
		capture.next_pid   = child_pid;
		*request.child_pid = child_pid;
		return 0;
	}

	auto ExpectSpawnWiresVerdictSocket() -> bool {
		std::array<int, 2> gate{-1, -1};
		if (!Expect(pipe2(gate.data(), O_CLOEXEC) == 0, "spawn verdict test opens its gate")) {
			return false;
		}
		const howdy::native::ScopedFd                      gate_read(gate.at(0));
		const howdy::native::ScopedFd                      gate_write(gate.at(1));
		const ScopedSigchldAction                          ignored(SIG_IGN, 0);
		howdy::test::prompt_coordinator::PosixSpawnCapture capture;
		capture.spawn_gate_fd = gate_read.Get();
		auto operations       = howdy::test::prompt_coordinator::PosixSpawnOperations(&capture);
		operations.spawn      = SpawnVerdictWriter;
		howdy::pam::SpawnedCompareProcess                          process;
		const howdy::test::prompt_coordinator::CompareRequestFiles files;
		const int                                                  result =
		    howdy::pam::compare_process::Spawn(files.Request(), &process, operations);
		bool       ok = Expect(ignored.Valid() && result == 0 && process.child.HasPidfd() &&
		                           process.verdict_fd.Valid(),
		                       "spawn returns a pidfd and a verdict socket");
		const char go = '1';
		ok &= Expect(write(gate_write.Get(), &go, 1) == 1, "spawn verdict test opens the gate");
		const int status = howdy::pam::compare_process::WaitUntil(
		    process, std::chrono::steady_clock::now() + std::chrono::seconds(2), nullptr, nullptr,
		    -1);
		ok &= Expect(status ==
		                 howdy::native::EncodeWaitExitStatus(howdy::native::CompareExit::kTooDark),
		             "the spawned child's verdict reaches the wait under SIG_IGN");
		return ok;
	}

	auto ExpectDeadlinePollTimeoutBounds() -> bool {
		using howdy::pam::auth_helper_process::internal::DeadlinePollTimeout;
		using howdy::pam::auth_helper_process::internal::HelperDeadline;
		const auto now         = std::chrono::steady_clock::now();
		const int  bounded_pos = DeadlinePollTimeout(now + std::chrono::milliseconds(50));
		return Expect(DeadlinePollTimeout(HelperDeadline::min()) == 0,
		              "minimum deadline clamps poll timeout to zero") &&
		       Expect(DeadlinePollTimeout(now - std::chrono::milliseconds(1)) == 0,
		              "past deadline clamps poll timeout to zero") &&
		       Expect(DeadlinePollTimeout(HelperDeadline::max()) == std::numeric_limits<int>::max(),
		              "distant future deadline saturates poll timeout at INT_MAX") &&
		       Expect(bounded_pos > 0 && bounded_pos <= 100,
		              "near-term deadline stays positive within millisecond range");
	}

	enum class PidfdFault : std::uint8_t {
		kNegativePid,
		kZeroPid,
		kMissingPidfd,
		kClosedPidfd,
		kNonPidfd,
		kReusedFdSlot,
	};

	auto IsCompareAuthSuccess(int status) -> bool {
		return WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS;
	}

	void ReapIfStillAlive(pid_t pid) {
		if (pid <= 0 || ChildReaped(pid)) {
			return;
		}
		(void)kill(pid, SIGKILL);
		(void)howdy::native::RetryOnEintr([pid] -> pid_t {
			return waitpid(pid, nullptr, 0);
		});
	}

	auto BuildFaultedPidfdChild(pid_t child_pid, PidfdFault fault, const char *label, bool &ok)
	    -> howdy::pam::runtime::TrackedChild {
		using howdy::pam::runtime::TrackedChild;
		if (fault == PidfdFault::kMissingPidfd) {
			return TrackedChild::WithoutPidfd(child_pid);
		}
		if (fault == PidfdFault::kNonPidfd) {
			howdy::native::ScopedFd fd(open("/dev/null", O_RDONLY | O_CLOEXEC));
			ok &= Expect(fd.Valid(), std::string(label) + ": open non-pidfd");
			return {child_pid, std::move(fd)};
		}
		auto         pidfd  = howdy::pam::runtime::OpenChildPidfd(child_pid);
		const int    fd_num = pidfd.Get();
		TrackedChild child(child_pid, std::move(pidfd));
		// Simulate host closing the pidfd (and optionally reusing the exact fd slot).
		ok &= Expect(fd_num >= 0 && close(fd_num) == 0, std::string(label) + ": close pidfd");
		if (fault == PidfdFault::kReusedFdSlot) {
			howdy::native::ScopedFd null_fd(open("/dev/null", O_RDONLY | O_CLOEXEC));
			if (null_fd.Valid() && null_fd.Get() == fd_num) {
				// The tracked child already owns this slot. Keep the replacement live for the wait.
				(void)null_fd.Release();
			} else {
				ok &=
				    Expect(null_fd.Valid() && fd_num >= 0 && dup2(null_fd.Get(), fd_num) == fd_num,
					       std::string(label) + ": reuses closed fd slot");
			}
		}
		return child;
	}

	auto ExpectComparePidfdFailureMatrix() -> bool {
		using howdy::native::CompareExit;
		using howdy::pam::runtime::TrackedChild;
		const int abort_status = howdy::native::EncodeWaitExitStatus(CompareExit::kAbort);

		struct ComparePidfdCase {
			const char *label;
			PidfdFault  fault;
		};

		constexpr auto compare_pidfd_cases = std::to_array<ComparePidfdCase>({
		    {.label = "negative pid", .fault = PidfdFault::kNegativePid},
		    {.label = "zero pid", .fault = PidfdFault::kZeroPid},
		    {.label = "missing pidfd", .fault = PidfdFault::kMissingPidfd},
		    {.label = "closed pidfd", .fault = PidfdFault::kClosedPidfd},
		    {.label = "non-pidfd descriptor", .fault = PidfdFault::kNonPidfd},
		    {.label = "reused pidfd slot", .fault = PidfdFault::kReusedFdSlot},
		});

		bool ok = true;
		for (const auto &test_case : compare_pidfd_cases) {
			pid_t                             child_pid = -1;
			howdy::pam::SpawnedCompareProcess process;
			if (test_case.fault == PidfdFault::kNegativePid) {
				process.child = TrackedChild::WithoutPidfd(-1);
			} else if (test_case.fault == PidfdFault::kZeroPid) {
				process.child = TrackedChild::WithoutPidfd(0);
			} else {
				child_pid = SpawnBlockedChild();
				ok &= Expect(child_pid > 0, std::string(test_case.label) + ": spawns child");
				if (child_pid <= 0) {
					continue;
				}
				process.child =
				    BuildFaultedPidfdChild(child_pid, test_case.fault, test_case.label, ok);
			}
			const int status = howdy::pam::compare_process::WaitUntil(
			    process, std::chrono::steady_clock::now() + std::chrono::milliseconds(50), nullptr,
			    nullptr, -1);
			ok &= Expect(status == abort_status && !IsCompareAuthSuccess(status),
			             std::string("compare ") + test_case.label +
			                 " fails closed without auth success");
			ReapIfStillAlive(child_pid);
		}
		return ok;
	}

	auto ExpectHelperPidfdFailureMatrix() -> bool {
		using howdy::pam::auth_helper_process::internal::HelperWaitResult;
		using howdy::pam::auth_helper_process::internal::WaitForHelperProcessUntil;

		struct HelperPidfdCase {
			const char *label;
			PidfdFault  fault;
		};

		constexpr auto helper_pidfd_cases = std::to_array<HelperPidfdCase>({
		    {.label = "closed pidfd", .fault = PidfdFault::kClosedPidfd},
		    {.label = "non-pidfd descriptor", .fault = PidfdFault::kNonPidfd},
		    {.label = "reused pidfd slot", .fault = PidfdFault::kReusedFdSlot},
		});

		bool ok = true;
		for (const auto &test_case : helper_pidfd_cases) {
			const pid_t child_pid = SpawnBlockedChild();
			ok &=
			    Expect(child_pid > 0, std::string("helper ") + test_case.label + ": spawns child");
			if (child_pid <= 0) {
				continue;
			}
			auto child  = BuildFaultedPidfdChild(child_pid, test_case.fault, test_case.label, ok);
			int  status = 0;
			const auto waited = WaitForHelperProcessUntil(
			    child, std::chrono::steady_clock::now() + std::chrono::milliseconds(50), &status);
			ok &= Expect(waited == HelperWaitResult::kWaitError,
			             std::string("helper ") + test_case.label + " fails closed as wait error");
			ReapIfStillAlive(child_pid);
		}
		return ok;
	}

	auto ExpectVerdictDescriptorFailureMatrix() -> bool {
		using howdy::native::CompareExit;
		const int abort_status = howdy::native::EncodeWaitExitStatus(CompareExit::kAbort);

		enum class VerdictFault : std::uint8_t {
			kMissingFd,
			kClosedFd,
			kNonSocketFd,
			kReusedFdSlot,
			kEmptyVerdict,
			kOversizedRecord,
			kMultipleRecords,
		};

		struct VerdictCase {
			const char  *label;
			VerdictFault fault;
		};

		constexpr auto verdict_cases = std::to_array<VerdictCase>({
		    {.label = "missing verdict fd", .fault = VerdictFault::kMissingFd},
		    {.label = "closed verdict fd", .fault = VerdictFault::kClosedFd},
		    {.label = "non-socket verdict fd", .fault = VerdictFault::kNonSocketFd},
		    {.label = "reused verdict fd slot", .fault = VerdictFault::kReusedFdSlot},
		    {.label = "empty verdict", .fault = VerdictFault::kEmptyVerdict},
		    {.label = "oversized verdict record", .fault = VerdictFault::kOversizedRecord},
		    {.label = "multiple verdict records", .fault = VerdictFault::kMultipleRecords},
		});

		bool                      ok = true;
		const ScopedSigchldAction ignored(SIG_IGN, 0);
		ok &= Expect(ignored.Valid(), "descriptor matrix ignores SIGCHLD for verdict cases");
		for (const auto &test_case : verdict_cases) {
			VerdictChild child;
			if (test_case.fault == VerdictFault::kEmptyVerdict) {
				child = StartVerdictChild(-1, EXIT_SUCCESS);
			} else if (test_case.fault == VerdictFault::kOversizedRecord) {
				child = StartVerdictChild(EXIT_SUCCESS, EXIT_SUCCESS, 1, 2);
			} else if (test_case.fault == VerdictFault::kMultipleRecords) {
				child = StartVerdictChild(EXIT_SUCCESS, EXIT_SUCCESS, 2, 1);
			} else {
				child = StartVerdictChild(EXIT_SUCCESS, EXIT_SUCCESS);
			}
			ok &= Expect(child.process.child.HasPidfd(),
			             std::string("verdict ") + test_case.label + ": has pidfd");
			if (!child.process.child.HasPidfd()) {
				continue;
			}
			if (test_case.fault == VerdictFault::kMissingFd) {
				child.process.verdict_fd.Reset();
			} else if (test_case.fault == VerdictFault::kClosedFd) {
				ok &= Expect(close(child.process.verdict_fd.Get()) == 0, "close verdict socket");
			} else if (test_case.fault == VerdictFault::kNonSocketFd) {
				child.process.verdict_fd.Reset(open("/dev/null", O_RDONLY | O_CLOEXEC));
				ok &=
				    Expect(child.process.verdict_fd.Valid(), "open non-socket verdict descriptor");
			} else if (test_case.fault == VerdictFault::kReusedFdSlot) {
				const int slot = child.process.verdict_fd.Get();
				ok &= Expect(close(slot) == 0, "close verdict slot before reuse");
				std::array<int, 2> pipe_fds{-1, -1};
				const bool pipe_opened = pipe2(pipe_fds.data(), O_CLOEXEC | O_NONBLOCK) == 0;
				ok &= Expect(pipe_opened, "verdict reused fd slot: creates replacement pipe");
				if (pipe_opened) {
					const std::array<unsigned char, 2> payload{0, 0};
					const ssize_t written = write(pipe_fds.at(1), payload.data(), payload.size());
					ok &= Expect(std::cmp_equal(written, payload.size()),
					             "verdict reused fd slot: writes replacement payload");
					(void)close(pipe_fds.at(1));
					if (pipe_fds.at(0) != slot) {
						ok &= Expect(dup2(pipe_fds.at(0), slot) == slot,
						             "verdict reused fd slot: binds replacement pipe to slot");
						(void)close(pipe_fds.at(0));
					}
				}
			}

			const int status = RunVerdictChild(child);
			ok &= Expect(status == abort_status && !IsCompareAuthSuccess(status),
			             std::string("verdict ") + test_case.label +
			                 " fails closed without auth success");
		}
		return ok;
	}

	auto ExpectTrackedChildStateRetention() -> bool {
		using howdy::native::CompareExit;
		using howdy::pam::auth_helper_process::internal::TerminateAndReapHelperProcess;
		using howdy::pam::runtime::TrackedChild;
		const int abort_status = howdy::native::EncodeWaitExitStatus(CompareExit::kAbort);

		const pid_t child_pid = SpawnExitingChild(0);
		bool        ok        = Expect(child_pid > 0, "state retention test spawns child");
		if (child_pid <= 0) {
			return ok;
		}
		auto pidfd = howdy::pam::runtime::OpenChildPidfd(child_pid);
		ok &= Expect(howdy::native::RetryOnEintr([child_pid] -> pid_t {
			             return waitpid(child_pid, nullptr, 0);
		             }) == child_pid,
		             "state retention test reaps child externally");
		howdy::pam::SpawnedCompareProcess process{
		    .child = TrackedChild(child_pid, std::move(pidfd)),
		};
		const int status = howdy::pam::compare_process::WaitUntil(
		    process, std::chrono::steady_clock::now() + std::chrono::seconds(1), nullptr, nullptr,
		    -1);
		ok &= Expect(status == abort_status && process.child.WasReapedElsewhere(),
		             "wait records reaped-elsewhere on the owned TrackedChild");
		howdy::pam::compare_process::CancelAndReap(process.child);
		TerminateAndReapHelperProcess(process.child);
		ok &= Expect(process.child.WasReapedElsewhere(),
		             "cleanup preserves reaped-elsewhere state without reconstruction");
		return ok;
	}

	// Table-driven regression coverage for invalid, missing, closed, non-pidfd, malformed, and
	// reused descriptor slots across compare and auth-helper waits. Every failure must fail closed
	// and never produce authentication success (EXIT_SUCCESS).
	auto ExpectDescriptorFailureMatrix() -> bool {
		return ExpectComparePidfdFailureMatrix() && ExpectHelperPidfdFailureMatrix() &&
		       ExpectVerdictDescriptorFailureMatrix() && ExpectTrackedChildStateRetention();
	}

	auto ExpectProcessWaiting() -> bool {
		bool ok = true;
		ok &= ExpectDeadlinePollTimeoutBounds();
		const pid_t compare_child_pid = SpawnExitingChild(7);
		ok &= Expect(compare_child_pid > 0, "spawns compare child");
		if (compare_child_pid > 0) {
			const int status = howdy::test::prompt_coordinator::WaitUntilForTestChild(
			    compare_child_pid, std::chrono::steady_clock::now() + std::chrono::seconds(1),
			    nullptr, nullptr, -1);
			ok &= Expect(WIFEXITED(status) && WEXITSTATUS(status) == 7,
			             "compare wait preserves child exit status");
		}

		const pid_t helper_child_pid = SpawnExitingChild(9);
		ok &= Expect(helper_child_pid > 0, "spawns helper child");
		if (helper_child_pid > 0) {
			int  status       = 0;
			auto helper_child = howdy::pam::runtime::TrackedChild::WithoutPidfd(helper_child_pid);
			const auto waited =
			    howdy::pam::auth_helper_process::internal::WaitForHelperProcessUntil(
			        helper_child, std::chrono::steady_clock::now() + std::chrono::seconds(5),
			        &status);
			ok &= Expect(
			    waited == howdy::pam::auth_helper_process::internal::HelperWaitResult::kExited &&
			        WIFEXITED(status) && WEXITSTATUS(status) == 9,
			    "helper wait preserves child exit status");
		}

		constexpr pid_t nonexistent_child = std::numeric_limits<pid_t>::max();
		const int       compare_failure   = howdy::test::prompt_coordinator::WaitUntilForTestChild(
		    nonexistent_child, std::chrono::steady_clock::now() + std::chrono::seconds(1), nullptr,
		    nullptr, -1);
		const auto abort_code = static_cast<int>(howdy::native::CompareExit::kAbort);
		ok &= Expect(WIFEXITED(compare_failure) && WEXITSTATUS(compare_failure) == abort_code,
		             "compare wait failure returns abort status");
		int  helper_failure_status = 0;
		auto nonexistent_helper =
		    howdy::pam::runtime::TrackedChild::WithoutPidfd(nonexistent_child);
		ok &= Expect(
		    howdy::pam::auth_helper_process::internal::WaitForHelperProcessUntil(
		        nonexistent_helper, std::chrono::steady_clock::now() + std::chrono::seconds(1),
		        &helper_failure_status) ==
		        howdy::pam::auth_helper_process::internal::HelperWaitResult::kReapedElsewhere,
		    "helper wait on a process that is not a child reports it gone");
		// Past the deadline, a helper gone elsewhere counts as a timeout, as one the wait
		// collects late does; the prepare uses the same rule for a helper gone before its pidfd.
		auto nonexistent_after_deadline =
		    howdy::pam::runtime::TrackedChild::WithoutPidfd(nonexistent_child);
		ok &= Expect(howdy::pam::auth_helper_process::internal::WaitForHelperProcessUntil(
		                 nonexistent_after_deadline,
		                 std::chrono::steady_clock::now() - std::chrono::milliseconds(1),
		                 &helper_failure_status) ==
		                 howdy::pam::auth_helper_process::internal::HelperWaitResult::kTimedOut,
		             "helper gone elsewhere after its deadline counts as a timeout");

		// Any other wait failure is an error, not a helper gone elsewhere: a descriptor that is
		// not a pidfd makes the pidfd wait fail with EBADF while the child still runs.
		const pid_t             unwaitable_child = SpawnBlockedChild();
		howdy::native::ScopedFd not_a_pidfd(open("/dev/null", O_RDONLY | O_CLOEXEC));
		ok &= Expect(unwaitable_child > 0 && not_a_pidfd.Valid(),
		             "spawns helper child to fail waiting");
		if (unwaitable_child > 0 && not_a_pidfd.Valid()) {
			int                               unwaitable_status = 0;
			howdy::pam::runtime::TrackedChild unwaitable(unwaitable_child, std::move(not_a_pidfd));
			const auto                        waited =
			    howdy::pam::auth_helper_process::internal::WaitForHelperProcessUntil(
			        unwaitable, std::chrono::steady_clock::now() + std::chrono::seconds(1),
			        &unwaitable_status);
			ok &= Expect(
			    waited == howdy::pam::auth_helper_process::internal::HelperWaitResult::kWaitError,
			    "helper wait failure is reported as an error");
		}
		if (unwaitable_child > 0) {
			// The failed wait could not stop it either, so the test does.
			(void)kill(unwaitable_child, SIGKILL);
			ok &= Expect(howdy::native::RetryOnEintr([&] -> pid_t {
				             return waitpid(unwaitable_child, nullptr, 0);
			             }) == unwaitable_child,
			             "reaps helper child after failed wait");
		}

		const pid_t cancelled_child = SpawnBlockedChild();
		ok &= Expect(cancelled_child > 0, "spawns cancellable compare child");
		if (cancelled_child > 0) {
			const int cancelled_status = howdy::test::prompt_coordinator::WaitUntilForTestChild(
			    cancelled_child, std::chrono::steady_clock::now() + std::chrono::seconds(1),
			    nullptr, AlwaysCancelCompare, -1);
			ok &= Expect(WIFEXITED(cancelled_status) && WEXITSTATUS(cancelled_status) == abort_code,
			             "compare cancellation returns abort status");
			ok &= Expect(ChildReaped(cancelled_child), "compare cancellation reaps child");
		}

		ok &= ExpectTerminalOutcomePreserved(false);
		ok &= ExpectTerminalOutcomePreserved(true);
		ok &= ExpectReapedElsewhereFailsClosed();
		ok &= ExpectSignalledChildStatus();
		ok &= ExpectHelperTrackedThroughPidfd();
		ok &= ExpectVerdictWhenReapedElsewhere();
		ok &= ExpectSpawnWiresVerdictSocket();
		ok &= ExpectDescriptorFailureMatrix();

		const pid_t cleanup_child = SpawnSigtermIgnoringChild();
		ok &= Expect(cleanup_child > 0, "spawns compare child for noexcept cleanup");
		if (cleanup_child > 0) {
			auto cleanup = howdy::pam::runtime::TrackedChild::WithoutPidfd(cleanup_child);
			howdy::pam::compare_process::CancelAndReap(cleanup);
			ok &= Expect(ChildReaped(cleanup_child), "noexcept compare cleanup reaps child");
		}

		const pid_t timed_out_child = SpawnSigtermIgnoringChild();
		ok &= Expect(timed_out_child > 0, "spawns SIGTERM-resistant compare child");
		if (timed_out_child > 0) {
			const int timed_out_status = howdy::test::prompt_coordinator::WaitUntilForTestChild(
			    timed_out_child, std::chrono::steady_clock::now(), nullptr, nullptr, -1);
			const int timeout_code = static_cast<int>(howdy::native::CompareExit::kTimeoutReached);
			ok &=
			    Expect(WIFEXITED(timed_out_status) && WEXITSTATUS(timed_out_status) == timeout_code,
				       "compare timeout kills SIGTERM-resistant child");
			ok &= Expect(ChildReaped(timed_out_child),
			             "compare timeout reaps SIGTERM-resistant child");
		}

		return ok;
	}

}  // namespace

auto main() -> int try {
	return ExpectProcessWaiting() ? 0 : 1;
} catch (const std::exception &error) {
	(void)howdy::test::Expect(false, error.what());
	return 1;
}
