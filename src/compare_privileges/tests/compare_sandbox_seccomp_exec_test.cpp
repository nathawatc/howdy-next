#include "base/strong_types.hpp"
#include "compare_privileges/hardening_proofs.hpp"
#include "compare_privileges_testing/forge_proofs.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "compare_sandbox_testing/forge_proofs.hpp"
#include "compare_test/compare_sandbox_test_groups.hpp"
#include "support/eintr.hpp"
#include "support/scoped_fd.hpp"
#include "test_outcome.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <linux/bpf_common.h>
#include <linux/filter.h>
#include <linux/prctl.h>
#include <linux/seccomp.h>
#include <linux/uvcvideo.h>
#include <linux/videodev2.h>

namespace {

	using howdy::native::CompareSeccompResult;
	using howdy::native::CompareSeccompStatus;
	using howdy::native::RetryOnEintr;
	using howdy::native::ScopedFd;
	using howdy::test::Expect;
	using howdy::test::kSkip;
	using howdy::test::Skip;

	constexpr std::array<std::string_view, 4> kActions{
	    "allowed",
	    "bad-prctl",
	    "bad-syscall",
	    "bad-clone",
	};

	// Requests the filter lets through: isatty queries plus V4L2 and UVC camera requests.
	constexpr auto kPermittedIoctls = std::to_array<__u32>({
	    howdy::test::compare_sandbox::kTcgets,
	    howdy::test::compare_sandbox::kTcgets2,
	    howdy::test::compare_sandbox::kTiocgwinsz,
	    static_cast<__u32>(VIDIOC_QUERYCAP),
	    static_cast<__u32>(VIDIOC_DQBUF),
	    static_cast<__u32>(VIDIOC_S_EXT_CTRLS),
	    static_cast<__u32>(UVCIOC_CTRL_QUERY),
	});
	// Requests the filter must refuse on an inherited terminal: TIOCSTI, TIOCLINUX, TIOCSETD,
	// TCSETS, TCSETS2 (a terminal request that does carry direction bits), VT_ACTIVATE,
	// KDSETMODE, and FIONREAD.
	constexpr auto kRefusedIoctls = std::to_array<__u32>({
	    0x5412U,
	    0x541CU,
	    0x5423U,
	    0x5402U,
	    0x402C542BU,
	    0x5606U,
	    0x4B3AU,
	    0x541BU,
	});

	// /dev/null answers every ioctl with ENOTTY, so a request the filter lets through is told
	// apart from one it refuses with EPERM.
	auto ProbeIoctlFilter(int fd) -> int {
		const auto ioctl_errno = [fd](__u32 request) -> int {
			std::uint64_t argument = 0;
			errno                  = 0;
			return syscall(SYS_ioctl, fd, std::uint64_t{request}, &argument) == -1 ? errno : 0;
		};
		if (!std::ranges::all_of(kPermittedIoctls, [&](__u32 request) -> bool {
			    return ioctl_errno(request) == ENOTTY;
		    })) {
			return 8;
		}
		if (!std::ranges::all_of(kRefusedIoctls, [&](__u32 request) -> bool {
			    return ioctl_errno(request) == EPERM;
		    })) {
			return 9;
		}
		return 0;
	}

	// mremap is denied without killing, so realloc of an mmapped block falls back to copying.
	auto ProbeMremapDenied() -> bool {
		constexpr std::size_t size = 1024UZ * 1024UZ;
		void                 *block =
		    mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (block == MAP_FAILED) {
			return false;
		}
		errno             = 0;
		const bool denied = mremap(block, size, size * 2, MREMAP_MAYMOVE) == MAP_FAILED &&
		                    errno == ENOMEM && munmap(block, size) == 0;
		auto      *bytes  = static_cast<unsigned char *>(malloc(size));
		if (bytes == nullptr) {
			return false;
		}
		std::memset(bytes, 0x5A, size);
		auto *grown = static_cast<unsigned char *>(realloc(bytes, size * 8));
		if (grown == nullptr) {
			free(bytes);
			return false;
		}
		const bool kept = std::span(grown, size).back() == 0x5A;
		free(grown);
		return denied && kept;
	}

	auto ProbeErrnoDenials(int ioctl_probe_fd) -> int {
		return ProbeMremapDenied() ? ProbeIoctlFilter(ioctl_probe_fd) : 10;
	}

	// Clears dumpable directly rather than through DisableCompareTracing so the probe still runs
	// under strace or a debugger, where the tracer check would fail it.
	auto ApplyNonDumpableSandbox() -> bool {
		return prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) == 0 &&
		       howdy::native::ApplyCompareSandbox(
		           howdy::native::CompareSandboxProofTestAccess::ForgeForTest(),
		           howdy::native::TimeoutSeconds{1})
		           .has_value() &&
		       prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) == 0;
	}

	auto InstallSeccompForProbe() -> CompareSeccompResult {
		auto       dropped = howdy::native::ComparePrivilegeProofTestAccess::ForgeForTest();
		const auto install = [&]
		    -> std::expected<howdy::native::LockedDownProof, howdy::native::CompareSeccompResult> {
			return howdy::native::InstallCompareSeccomp(std::move(dropped));
		};
		const auto proof    = install();
		const auto repeated = install();
		if (repeated || repeated.error().status != CompareSeccompStatus::kInvalidDependencies ||
		    repeated.error().error_number != EINVAL) {
			return {.status = CompareSeccompStatus::kInvalidDependencies};
		}
		const auto &result        = proof ? proof->Result() : proof.error();
		const bool expected_proof = result.status == CompareSeccompStatus::kOk ||
		                            result.status == CompareSeccompStatus::kUnsupported ||
		                            result.status == CompareSeccompStatus::kUnsupportedArchitecture;
		if (proof.has_value() != expected_proof) {
			return {.status = CompareSeccompStatus::kInvalidDependencies};
		}
		return result;
	}

	auto ProbeAllowedSyscalls(int ioctl_probe_fd) -> int {
		errno = 0;
		if (open("/proc/sys/vm/overcommit_memory", O_RDONLY | O_CLOEXEC) != -1 || errno != EACCES) {
			return 6;
		}
		if (getpid() <= 0) {
			return 3;
		}
#ifdef PR_SET_NAME
		if (prctl(PR_SET_NAME, "probe", 0, 0, 0) != 0) {
			return 4;
		}
#endif
#ifdef PR_GET_NAME
		std::array<char, 16> name_buffer{};
		if (prctl(PR_GET_NAME, name_buffer.data(), 0, 0, 0) != 0) {
			return 5;
		}
#endif
#ifdef SYS_clone3
		errno = 0;
		if (syscall(SYS_clone3, nullptr, 0) != -1 || errno != ENOSYS) {
			return 7;
		}
#endif
		std::thread thread_probe([] -> void {});
		thread_probe.join();

		if (const int denied_result = ProbeErrnoDenials(ioctl_probe_fd); denied_result != 0) {
			return denied_result;
		}
		return write(STDOUT_FILENO, "+", 1) == 1 ? 0 : 1;
	}

	auto RunSeccompChildProbe(std::string_view action) -> int {
		if (!std::ranges::contains(kActions, action)) {
			return 1;
		}
		constexpr std::size_t non_main_arena_block_size = 256UZ * 1024UZ;
		void                 *non_main_arena_block      = nullptr;
		std::thread           arena_worker([&non_main_arena_block] -> void {
			non_main_arena_block = malloc(non_main_arena_block_size);
			if (non_main_arena_block != nullptr) {
				std::memset(non_main_arena_block, 0x5A, non_main_arena_block_size);
			}
		});
		arena_worker.join();
		if (non_main_arena_block == nullptr) {
			return 1;
		}

		// Opened before the filter, which refuses open afterwards.
		const int ioctl_probe_fd = open("/dev/null", O_RDWR | O_CLOEXEC);
		if (ioctl_probe_fd < 0) {
			free(non_main_arena_block);
			return 1;
		}

		if (!ApplyNonDumpableSandbox()) {
			free(non_main_arena_block);
			return 1;
		}
		const auto result = InstallSeccompForProbe();
		if (result.status == CompareSeccompStatus::kUnsupported) {
			free(non_main_arena_block);
			constexpr std::array unavailable{ENOSYS, EINVAL, ENOTSUP, EOPNOTSUPP};
			return std::ranges::contains(unavailable, result.error_number) ? kSkip : 1;
		}
		if (result.status != CompareSeccompStatus::kOk || result.error_number != 0) {
			free(non_main_arena_block);
			return 2;
		}

		if (action == "allowed") {
			// Exercise glibc non-main-arena trimming (heap_trim -> __open_nocancel), which
			// probes /proc/sys/vm/overcommit_memory when freeing large worker-thread allocations
			// such as OpenCV DNN model weights during FaceModel destruction.
			free(non_main_arena_block);
			return ProbeAllowedSyscalls(ioctl_probe_fd);
		}
		free(non_main_arena_block);
		// A SIGSYS during startup or filter installation is not evidence of this denial.
		if (write(STDOUT_FILENO, "!", 1) != 1) {
			return 1;
		}
		if (action == "bad-prctl") {
			(void)prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
			return 1;
		}
		if (action == "bad-syscall") {
#ifdef SYS_getpgid
			(void)syscall(SYS_getpgid, 0);
#elifdef SYS_uname
			(void)syscall(SYS_uname, nullptr);
#else
			(void)syscall(99999);
#endif
			return 1;
		}
		if (action == "bad-clone") {
#ifdef SYS_clone
			(void)syscall(SYS_clone, 0, nullptr, nullptr, nullptr, 0);
#elifdef SYS_fork
			(void)syscall(SYS_fork);
#endif
		}
		return 1;
	}

	auto RunSubprocessCheck(std::string_view action) -> int {
		std::string           program("howdy_compare_sandbox_test");
		std::string           mode("--seccomp-probe");
		std::string           action_arg(action);
		std::array<char *, 4> arguments = {program.data(), mode.data(), action_arg.data(), nullptr};
		// Pass an empty environment to prevent inherited LD_PRELOAD, sanitizer, or runtime
		// variables from executing extra syscalls or spawning threads before seccomp installation.
		std::array<char *, 1> environment = {nullptr};
		std::array<int, 2>    pipe_fds{};
		if (!Expect(pipe2(pipe_fds.data(), O_CLOEXEC | O_NONBLOCK) == 0,
		            "create probe marker pipe")) {
			return 1;
		}
		const ScopedFd             reader(pipe_fds.at(0));
		ScopedFd                   writer(pipe_fds.at(1));
		posix_spawn_file_actions_t files{};
		if (!Expect(posix_spawn_file_actions_init(&files) == 0, "initialize probe file actions")) {
			return 1;
		}
		pid_t      pid = -1;
		const bool spawned =
		    posix_spawn_file_actions_adddup2(&files, writer.Get(), STDOUT_FILENO) == 0 &&
		    posix_spawn(&pid, "/proc/self/exe", &files, nullptr, arguments.data(),
			            environment.data()) == 0;
		bool ok =
		    Expect(posix_spawn_file_actions_destroy(&files) == 0, "destroy probe file actions");
		ok &= Expect(writer.Close(), "close parent marker writer");
		int status = 0;
		if (!Expect(spawned && pid > 0 && RetryOnEintr([&] -> pid_t {
			                                  return waitpid(pid, &status, 0);
		                                  }) == pid,
		            "spawn and reap " + action_arg)) {
			return 1;
		}
		std::array<char, 2> marker{};
		const auto          count = RetryOnEintr([&] -> ssize_t {
			return read(reader.Get(), marker.data(), marker.size());
		});
		if (WIFEXITED(status) && WEXITSTATUS(status) == kSkip) {
			return ok && Expect(count == 0, "unsupported probe did not reach denial") ? kSkip : 1;
		}
		const bool expected =
		    action == "allowed"
		        ? marker.front() == '+' && WIFEXITED(status) && WEXITSTATUS(status) == 0
		        : marker.front() == '!' && WIFSIGNALED(status) && WTERMSIG(status) == SIGSYS;
		ok &= Expect(count == 1 && expected,
		             "live seccomp " + action_arg + ", status=" + std::to_string(status));
		return ok ? 0 : 1;
	}

#ifdef SYS_seccomp

	// How an emulated kernel answers seccomp(2): always `error_number`, or, when it accepts filter
	// mode, only once it is handed a program (a null one reaches the real kernel and faults).
	struct EmulatedSeccomp {
		int  error_number        = 0;
		bool accepts_filter_mode = false;
	};

	// Puts the emulation in front of the production filter install. Never returns.
	[[noreturn]] void RunUnderEmulatedSeccomp(const EmulatedSeccomp &emulated,
	                                          CompareSeccompStatus   expected) {
		const auto error_action =
		    static_cast<__u32>(SECCOMP_RET_ERRNO) | static_cast<__u32>(emulated.error_number);
		const auto null_action =
		    emulated.accepts_filter_mode ? static_cast<__u32>(SECCOMP_RET_ALLOW) : error_action;
		constexpr auto program_argument =
		    static_cast<__u32>(offsetof(struct seccomp_data, args) + (2 * sizeof(__u64)));
		constexpr auto    load   = static_cast<__u16>(BPF_LD | BPF_W | BPF_ABS);
		constexpr auto    match  = static_cast<__u16>(BPF_JMP | BPF_JEQ | BPF_K);
		constexpr auto    ret    = static_cast<__u16>(BPF_RET | BPF_K);
		constexpr auto    number = static_cast<__u32>(offsetof(struct seccomp_data, nr));
		auto              filter = std::to_array<struct sock_filter>({
		    {.code = load, .jt = 0, .jf = 0, .k = number},
		    {.code = match, .jt = 0, .jf = 3, .k = SYS_seccomp},
		    {.code = load, .jt = 0, .jf = 0, .k = program_argument},
		    {.code = match, .jt = 0, .jf = 2, .k = 0},
		    {.code = ret, .jt = 0, .jf = 0, .k = null_action},
		    {.code = ret, .jt = 0, .jf = 0, .k = SECCOMP_RET_ALLOW},
		    {.code = ret, .jt = 0, .jf = 0, .k = error_action},
		});
		struct sock_fprog program{
		    .len    = static_cast<__u16>(filter.size()),
		    .filter = filter.data(),
		};
		if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
			_exit(1);
		}
		// Probe with no program: EINVAL here means no filter mode, not malformed BPF.
		if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, nullptr, 0, 0) != -1) {
			_exit(1);
		}
		if (errno == EINVAL || errno == ENOSYS) {
			_exit(kSkip);
		}
		if (errno != EFAULT || prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program, 0, 0) != 0) {
			_exit(1);
		}
		const auto result = InstallSeccompForProbe();
		_exit(result.status == expected && result.error_number == emulated.error_number ? 0 : 1);
	}

	auto ExpectEmulatedSeccomp(const EmulatedSeccomp &emulated, CompareSeccompStatus expected,
	                           const std::string &message) -> int {
		const pid_t child = fork();
		if (child == 0) {
			RunUnderEmulatedSeccomp(emulated, expected);
		}
		int status = 0;
		if (!Expect(child > 0 && RetryOnEintr([&] -> pid_t {
			                         return waitpid(child, &status, 0);
		                         }) == child,
		            message + ": run emulated seccomp child")) {
			return 1;
		}
		if (WIFEXITED(status) && WEXITSTATUS(status) == kSkip) {
			return kSkip;
		}
		return Expect(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		              message + ", status=" + std::to_string(status))
		           ? 0
				   : 1;
	}
#endif

	// Probes in a group share one prerequisite; contradictory availability is a failure.
	constexpr auto ProbeOutcome(std::span<const int> outcomes) -> int {
		for (const int result : outcomes) {
			if (result != outcomes.front()) {
				return 1;
			}
		}
		return outcomes.empty() ? 1 : outcomes.front();
	}

	static_assert(ProbeOutcome(std::array{0, 0}) == 0);
	static_assert(ProbeOutcome(std::array{kSkip, kSkip}) == kSkip);
	static_assert(ProbeOutcome(std::array{0, kSkip}) == 1);
	static_assert(ProbeOutcome(std::array{kSkip, 1}) == 1);
	static_assert(ProbeOutcome(std::array{1, kSkip}) == 1);

}  // namespace

auto RunCompareSandboxSeccompProbe(std::string_view action) -> int {
	return RunSeccompChildProbe(action);
}

auto TestUnsupportedSeccompInstall() -> bool {
	const auto result = InstallSeccompForProbe();
	return Expect(result.status == CompareSeccompStatus::kUnsupportedArchitecture &&
	                  result.error_number == 0,
	              "unsupported build issues a proof once without installing a filter");
}

auto RunLiveSeccompTests() -> int {
	std::array<int, kActions.size()> outcomes{};
	std::ranges::transform(kActions, outcomes.begin(), RunSubprocessCheck);
	const int result = ProbeOutcome(outcomes);
	if (result == kSkip) {
		return Skip("kernel lacks seccomp or filter mode").exit_code;
	}
	return Expect(result == 0, "all live seccomp probes succeed together") ? 0 : 1;
}

auto RunEmulatedSeccompTests() -> int {
#ifdef SYS_seccomp
	const std::array outcomes{
	    ExpectEmulatedSeccomp({.error_number = ENOSYS}, CompareSeccompStatus::kUnsupported,
		                      "kernel without seccomp is unsupported"),
	    ExpectEmulatedSeccomp({.error_number = EINVAL}, CompareSeccompStatus::kUnsupported,
		                      "kernel without filter mode is unsupported"),
	    ExpectEmulatedSeccomp({.error_number = EINVAL, .accepts_filter_mode = true},
		                      CompareSeccompStatus::kInstallationFailure,
		                      "filter rejected by a filter-capable kernel is a failure"),
	    ExpectEmulatedSeccomp({.error_number = EPERM}, CompareSeccompStatus::kInstallationFailure,
		                      "refused filter is a failure"),
	};
	const int result = ProbeOutcome(outcomes);
	if (result == kSkip) {
		return Skip("kernel lacks outer seccomp filter mode").exit_code;
	}
	return Expect(result == 0, "all emulated seccomp probes succeed together") ? 0 : 1;
#else
	return Skip("no seccomp syscall headers").exit_code;
#endif
}
