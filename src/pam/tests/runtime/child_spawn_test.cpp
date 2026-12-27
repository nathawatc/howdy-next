// Declare pid_t before <spawn.h> can declare it through <sched.h>.
#include <sys/types.h>

#ifdef HOWDY_HAVE_PIDFD_SPAWN
#	include <sys/wait.h>
#endif

#include "base/bit_flags.hpp"
#include "pam_test/runtime/pidfd_spawn.hpp"
#include "runtime/child_process.hpp"
#include "support/scoped_fd.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <spawn.h>
#include <stdlib.h>
#include <unistd.h>

#ifdef HOWDY_HAVE_PIDFD_SPAWN
namespace {

	struct PidfdSpawnState {
		bool force_enosys = false;
		// When set, pidfd_getpid fails with it: for every pidfd, or, with
		// getpid_fails_children_only, only for a pidfd of another process than this one.
		int  getpid_error               = 0;
		bool getpid_fails_children_only = false;
		int  calls                      = 0;
		int  injected_getpid_errors     = 0;
	};

	auto SpawnState() -> PidfdSpawnState & {
		static PidfdSpawnState state;
		return state;
	}

}  // namespace

// NOLINTBEGIN(bugprone-easily-swappable-parameters)
extern "C" auto TestPidfdSpawn(int *pidfd, const char *path,
                               const posix_spawn_file_actions_t *actions,
                               const posix_spawnattr_t *attributes, char *const argv[],
                               char *const envp[]) -> int __asm__("__wrap_pidfd_spawn");
extern "C" auto RealPidfdSpawn(int *pidfd, const char *path,
                               const posix_spawn_file_actions_t *actions,
                               const posix_spawnattr_t *attributes, char *const argv[],
                               char *const envp[]) -> int __asm__("__real_pidfd_spawn");

// Counts calls, and stands in for a kernel without clone3 when asked.
auto TestPidfdSpawn(int *pidfd, const char *path, const posix_spawn_file_actions_t *actions,
                    const posix_spawnattr_t *attributes, char *const argv[], char *const envp[])
    -> int {
	++SpawnState().calls;
	if (SpawnState().force_enosys) {
		return ENOSYS;
	}
	return RealPidfdSpawn(pidfd, path, actions, attributes, argv, envp);
}

// NOLINTEND(bugprone-easily-swappable-parameters)

extern "C" auto TestPidfdGetpid(int pidfd) -> pid_t __asm__("__wrap_pidfd_getpid");
extern "C" auto RealPidfdGetpid(int pidfd) -> pid_t __asm__("__real_pidfd_getpid");

// Stands in, when asked, for a pidfd_getpid that fails for a reason other than a reaped child:
// everywhere (no readable /proc/self/fdinfo), or only after SpawnChild's probe of this process
// passed.
auto TestPidfdGetpid(int pidfd) -> pid_t {
	auto &state = SpawnState();
	// The forced ENOSYS case must reach pidfd_spawn even without readable fdinfo.
	if (state.force_enosys) {
		return getpid();
	}
	const pid_t real = RealPidfdGetpid(pidfd);
	if (state.getpid_error != 0 && (!state.getpid_fails_children_only || real != getpid())) {
		++state.injected_getpid_errors;
		errno = state.getpid_error;
		return -1;
	}
	return real;
}
#endif

namespace {

	using howdy::native::ScopedFd;
	using howdy::pam::runtime::ChildState;
	using howdy::pam::runtime::SpawnChild;
	using howdy::pam::runtime::TrackedChild;
	using howdy::test::Expect;

	constexpr int kCheckedFd = 5;

	struct Spawned {
		int      result = -1;
		pid_t    pid    = -1;
		ScopedFd pidfd;
	};

	// Spawns this test binary in one of its child modes.
	// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
	auto SpawnSelf(std::string_view mode, std::string_view argument,
	               const posix_spawn_file_actions_t *actions = nullptr) -> Spawned {
		std::string           program("child_spawn_test");
		std::string           mode_text(mode);
		std::string           argument_text(argument);
		std::array<char *, 4> argv{program.data(), mode_text.data(), argument_text.data(), nullptr};
		std::array<char *, 1> envp{nullptr};
		Spawned               spawned;
		int                   pidfd = -1;
		spawned.result              = SpawnChild(&spawned.pid, &pidfd,
		                                         {
		                                             .path    = "/proc/self/exe",
		                                             .actions = actions,
		                                             .argv    = argv.data(),
		                                             .envp    = envp.data(),
		                                         });
		spawned.pidfd.Reset(pidfd);
		return spawned;
	}

	auto ValidPidfd(const ScopedFd &pidfd) -> bool {
		const int flags = fcntl(pidfd.Get(), F_GETFD);
		return pidfd.Get() > STDERR_FILENO && flags >= 0 &&
		       howdy::native::HasAnyBits(flags, FD_CLOEXEC);
	}

	auto ExitCode(Spawned spawned) -> int {
		if (spawned.result != 0 || spawned.pid <= 0) {
			return -1;
		}
		if (!spawned.pidfd.Valid()) {
			spawned.pidfd = howdy::pam::runtime::TakeSpawnedChildPidfd(spawned.pid, nullptr);
			if (!spawned.pidfd.Valid()) {
				return -1;
			}
		}
		const bool   valid = ValidPidfd(spawned.pidfd);
		TrackedChild child(spawned.pid, std::move(spawned.pidfd));
		int          status = 0;
		if (child.Wait(true, &status) != ChildState::kReaped || !WIFEXITED(status) || !valid) {
			return -1;
		}
		return WEXITSTATUS(status);
	}

	auto TestSpawnTakesPidfd() -> bool {
#ifdef HOWDY_HAVE_PIDFD_SPAWN
		const int calls_before = SpawnState().calls;
#endif
		auto spawned = SpawnSelf("--exit", "7");
		bool ok = Expect(spawned.result == 0 && spawned.pid > 0, "SpawnChild starts the child");
#ifdef HOWDY_HAVE_PIDFD_SPAWN
		ok &= Expect(SpawnState().calls == calls_before + 1 && spawned.pidfd.Valid(),
		             "pidfd_spawn returns a pidfd with the child");
#else
		ok &= Expect(!spawned.pidfd.Valid(), "without pidfd_spawn the caller takes the pidfd");
#endif
		ok &= Expect(ExitCode(std::move(spawned)) == 7,
		             "a close-on-exec pidfd above stderr tracks the child through reap");
		return ok;
	}

	auto TestFileActionsHonored() -> bool {
		std::array<int, 2> pipe_fds{-1, -1};
		if (!Expect(pipe2(pipe_fds.data(), O_CLOEXEC) == 0, "create a pipe")) {
			return false;
		}
		const ScopedFd             read_end(pipe_fds.at(0));
		const ScopedFd             write_end(pipe_fds.at(1));
		posix_spawn_file_actions_t actions;
		if (!Expect(posix_spawn_file_actions_init(&actions) == 0, "initialize spawn actions")) {
			return false;
		}
		if (!Expect(posix_spawn_file_actions_adddup2(&actions, write_end.Get(), kCheckedFd) == 0,
		            "build spawn file actions")) {
			(void)posix_spawn_file_actions_destroy(&actions);
			return false;
		}
		auto spawned = SpawnSelf("--check-fd", std::to_string(kCheckedFd), &actions);
		bool ok = Expect(posix_spawn_file_actions_destroy(&actions) == 0, "destroy spawn actions");
		ok &= Expect(ExitCode(std::move(spawned)) == 0,
		             "the child gets the descriptors the file actions place");
		return ok;
	}

	auto TestMissingPath() -> bool {
		std::array<char *, 1> argv{nullptr};
		pid_t                 pid    = -1;
		int                   pidfd  = -1;
		const int             result = SpawnChild(&pid, &pidfd,
		                                          {
		                                              .path    = "/nonexistent/howdy-child",
		                                              .actions = nullptr,
		                                              .argv    = argv.data(),
		                                              .envp    = argv.data(),
		                                          });
		return Expect(result == ENOENT && pid == -1 && pidfd == -1,
		              "a failed spawn reports its error and leaves no child or pidfd");
	}

#ifdef HOWDY_HAVE_PIDFD_SPAWN
	// Without clone3 (ENOSYS), the child comes from posix_spawn and the caller takes the pidfd.
	auto TestEnosysFallsBack() -> bool {
		const int calls_before    = SpawnState().calls;
		SpawnState().force_enosys = true;
		auto spawned              = SpawnSelf("--exit", "3");
		SpawnState().force_enosys = false;
		bool ok = Expect(SpawnState().calls == calls_before + 1 && spawned.result == 0 &&
		                     spawned.pid > 0 && !spawned.pidfd.Valid(),
		                 "ENOSYS from pidfd_spawn falls back to posix_spawn");
		ok &= Expect(ExitCode(std::move(spawned)) == 3,
		             "the fallback child is taken and reaped as before");
		return ok;
	}

	// Where pidfd_getpid does not work (it may need /proc/self/fdinfo), posix_spawn is used as
	// before pidfd_spawn, and the caller takes the pidfd.
	auto TestGetpidUnavailableFallsBack() -> bool {
		const int calls_before    = SpawnState().calls;
		const int errors_before   = SpawnState().injected_getpid_errors;
		SpawnState().getpid_error = EACCES;
		auto spawned              = SpawnSelf("--exit", "4");
		SpawnState().getpid_error = 0;
		bool ok = Expect(spawned.result == 0 && spawned.pid > 0 && !spawned.pidfd.Valid() &&
		                     SpawnState().calls == calls_before &&
		                     SpawnState().injected_getpid_errors == errors_before + 1,
		                 "where pidfd_getpid does not work, SpawnChild uses posix_spawn");
		ok &= Expect(ExitCode(std::move(spawned)) == 4,
		             "the posix_spawn child is taken and reaped as before");
		return ok;
	}

	// A pidfd_getpid failure other than ESRCH says nothing about the child, which may still be
	// running: SpawnChild stops and reaps it through the pidfd and fails the spawn.
	auto TestGetpidFailureStopsChild() -> bool {
		const int errors_before                 = SpawnState().injected_getpid_errors;
		SpawnState().getpid_error               = EIO;
		SpawnState().getpid_fails_children_only = true;
		auto spawned                            = SpawnSelf("--sleep", "30");
		SpawnState().getpid_error               = 0;
		SpawnState().getpid_fails_children_only = false;
		bool ok = Expect(SpawnState().injected_getpid_errors == errors_before + 1 &&
		                     spawned.result == EIO && spawned.pid == -1 && !spawned.pidfd.Valid(),
		                 "an unexpected pidfd_getpid failure fails the spawn");
		if (spawned.pid > 0 || spawned.pidfd.Valid()) {
			TrackedChild child(spawned.pid, std::move(spawned.pidfd));
			(void)howdy::pam::runtime::KillAndReap(child);
		}
		siginfo_t info{};
		ok &= Expect(waitid(P_ALL, 0, &info, WEXITED | WNOHANG) == -1 && errno == ECHILD,
		             "the running child is stopped and reaped before the spawn fails");
		return ok;
	}

	// A PAM application may run with stdio closed; the pidfd still stays clear of it.
	auto TestPidfdAboveClosedStdio() -> bool {
		const pid_t tester = fork();
		if (tester == 0) {
			for (const int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
				if (close(fd) != 0 && errno != EBADF) {
					_exit(EXIT_FAILURE);
				}
			}
			auto       spawned = SpawnSelf("--exit", "0");
			const bool direct  = spawned.pidfd.Valid();
			_exit(ExitCode(std::move(spawned)) == 0 && direct ? EXIT_SUCCESS : EXIT_FAILURE);
		}
		int status = 0;
		return Expect(tester > 0 && waitpid(tester, &status, 0) == tester && WIFEXITED(status) &&
		                  WEXITSTATUS(status) == EXIT_SUCCESS,
		              "the pidfd lands above stderr when stdio is closed");
	}
#endif

	// Child modes: exit with a code, sleep for some seconds, or check that a descriptor is open.
	// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
	auto RunChildMode(std::string_view mode, std::string_view argument) -> int {
		int         value  = 0;
		const auto *end    = std::to_address(argument.end());
		const auto  parsed = std::from_chars(std::to_address(argument.begin()), end, value);
		if (parsed.ec != std::errc{} || parsed.ptr != end || value < 0) {
			return EXIT_FAILURE;
		}
		if (mode == "--exit" && value <= 255) {
			return value;
		}
		if (mode == "--sleep") {
			(void)sleep(static_cast<unsigned int>(value));
			return EXIT_SUCCESS;
		}
		if (mode == "--check-fd") {
			return fcntl(value, F_GETFD) >= 0 ? EXIT_SUCCESS : EXIT_FAILURE;
		}
		return EXIT_FAILURE;
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	const auto arguments =
	    std::span(argv, argc > 0 ? static_cast<std::size_t>(argc) : std::size_t{0});
	if (arguments.size() == 3) {
		return RunChildMode(arguments.subspan(1).front(), arguments.back());
	}
	bool ok = true;
	if (arguments.size() == 2 && std::string_view(arguments.back()) == "--pidfd-spawn") {
		if (const int status = howdy::test::CheckPidfdSpawn(); status != 0) {
			return status;
		}
#ifdef HOWDY_HAVE_PIDFD_SPAWN
		ok &= TestSpawnTakesPidfd();
		ok &= TestGetpidFailureStopsChild();
		ok &= TestPidfdAboveClosedStdio();
#endif
		return ok ? 0 : 1;
	}
	if (arguments.size() != 1) {
		return 1;
	}
	ok &= TestFileActionsHonored();
	ok &= TestMissingPath();
#ifdef HOWDY_HAVE_PIDFD_SPAWN
	ok &= TestEnosysFallsBack();
	ok &= TestGetpidUnavailableFallsBack();
#else
	ok &= TestSpawnTakesPidfd();
#endif
	return ok ? 0 : 1;
}
