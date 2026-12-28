#include "pam_test/pam_test_support.hpp"
#include "pam_test/prompt/native_prompt_test_groups.hpp"
#include "pam_test/prompt/native_prompt_test_support.hpp"
#include "pam_testing/caller_thread.hpp"
#include "prompt/native_prompt_conversation.hpp"
#include "support/eintr.hpp"
#include "test_outcome.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#include <security/pam_appl.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

using howdy::test::Expect;

namespace {
	constexpr auto FailureBit(bool failed, unsigned shift) -> unsigned {
		return failed ? (1U << shift) : 0U;
	}

	constexpr int kBackgroundSetupFailure  = 2;
	constexpr int kBackgroundPromptFailure = 3;

	// Signal handlers can only report through a global.
	// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
	volatile sig_atomic_t background_signals = 0;

	void CountBackgroundSignal(int /*signal*/) {
		background_signals = background_signals + 1;
	}

	// Runs a prompt from a background process group of the terminal's session. Never returns.
	[[noreturn]] void RunBackgroundPrompt(const char *path) {
		struct sigaction action{};
		action.sa_handler = CountBackgroundSignal;  // no SA_RESTART
		std::array<ScopedFd, 2> abort_pipe;
		ScopedFd                tty_fd(open(path, O_RDWR | O_CLOEXEC | O_NOCTTY | O_NONBLOCK));
		if (setpgid(0, 0) != 0 || sigemptyset(&action.sa_mask) != 0 ||
		    sigaction(SIGTTOU, &action, nullptr) != 0 || signal(SIGALRM, SIG_DFL) == SIG_ERR ||
		    !tty_fd.Valid() || !OpenPipe(&abort_pipe) || tcgetpgrp(tty_fd.Get()) != getppid()) {
			_exit(kBackgroundSetupFailure);
		}
		auto const               conversation = CreateConversation({
		    .tty_fd         = std::move(tty_fd),
		    .abort_read_fd  = std::move(abort_pipe.at(0)),
		    .abort_write_fd = std::move(abort_pipe.at(1)),
		});
		const struct pam_message message{.msg_style = PAM_PROMPT_ECHO_OFF, .msg = "P: "};
		char                    *response = nullptr;
		alarm(5);  // a spinning prompt dies here instead of hanging the suite
		const int result = NativePromptConversationTestAccess::PromptInput(*conversation, message,
		                                                                   &response, true);
		_exit(result == PAM_CONV_ERR && response == nullptr && background_signals == 1
		          ? EXIT_SUCCESS
				  : kBackgroundPromptFailure);
	}

	// Owns the terminal as session leader so the prompt child's group is background but not
	// orphaned (an orphaned group gets EIO instead of SIGTTOU). Never returns.
	[[noreturn]] void RunBackgroundSession(const char *path) {
		if (setsid() < 0 || open(path, O_RDWR | O_CLOEXEC) < 0) {
			_exit(kBackgroundSetupFailure);
		}
		const pid_t prompt_child = fork();
		if (prompt_child == 0) {
			RunBackgroundPrompt(path);
		}
		int status = 0;
		if (prompt_child < 0 || howdy::native::RetryOnEintr([&] -> pid_t {
			                        return waitpid(prompt_child, &status, 0);
		                        }) != prompt_child) {
			_exit(kBackgroundSetupFailure);
		}
		_exit(WIFEXITED(status) ? WEXITSTATUS(status) : kBackgroundPromptFailure);
	}
}  // namespace

auto CheckTerminalPrerequisite(bool require_alias) -> int {
	ScopedFd master;
	ScopedFd slave;
	static_assert(TerminalDeviceUnavailable(ENOENT) && TerminalDeviceUnavailable(EACCES) &&
	              !TerminalDeviceUnavailable(EMFILE) && !TerminalDeviceUnavailable(ENOSPC) &&
	              !TerminalDeviceUnavailable(EIO) && !TerminalDeviceUnavailable(EINVAL));
	if (const auto result = TryOpenPtyPair(&master, &slave); result.error != 0) {
		const auto reason = std::string("open PTY pair: ") + std::strerror(result.error);
		if (result.unavailable) {
			return howdy::test::Skip(reason).exit_code;
		}
		(void)Expect(false, reason);
		return 1;
	}
	if (!require_alias) {
		return 0;
	}
	const pid_t child = fork();
	if (child == 0) {
		const char *path = ptsname(master.Get());
		if (path == nullptr || setsid() < 0) {
			_exit(EXIT_FAILURE);
		}
		const ScopedFd terminal(open(path, O_RDWR | O_CLOEXEC));
		if (!terminal.Valid() || tcgetpgrp(terminal.Get()) != getpgrp()) {
			_exit(EXIT_FAILURE);
		}
		const ScopedFd alias(open("/dev/tty", O_RDWR | O_CLOEXEC | O_NOCTTY));
		if (!alias.Valid() && TerminalDeviceUnavailable(errno)) {
			_exit(howdy::test::kSkip);
		}
		_exit(alias.Valid() && tcgetpgrp(alias.Get()) == getpgrp() ? EXIT_SUCCESS : EXIT_FAILURE);
	}
	int status = 0;
	if (!Expect(child > 0 && howdy::native::RetryOnEintr([&] -> pid_t {
		                         return waitpid(child, &status, 0);
	                         }) == child &&
	                WIFEXITED(status),
	            "run /dev/tty prerequisite probe")) {
		return 1;
	}
	if (WEXITSTATUS(status) == howdy::test::kSkip) {
		return howdy::test::Skip("/dev/tty unavailable in controlling PTY session").exit_code;
	}
	return Expect(WEXITSTATUS(status) == EXIT_SUCCESS, "verify controlling terminal alias") ? 0 : 1;
}

auto ExpectBackgroundTerminalSetupDoesNotSpin() -> bool {
	ScopedFd master_fd;
	ScopedFd slave_fd;
	if (!Expect(OpenPtyPair(&master_fd, &slave_fd), "background prompt test opens pty")) {
		return false;
	}
	char const *path = ptsname(master_fd.Get());
	if (!Expect(path != nullptr, "background prompt test resolves pty")) {
		return false;
	}
	const pid_t session = fork();
	if (session == 0) {
		RunBackgroundSession(path);
	}
	if (!Expect(session > 0, "background prompt test forks session")) {
		return false;
	}
	int         status = 0;
	const pid_t waited = howdy::native::RetryOnEintr([&] -> pid_t {
		return waitpid(session, &status, 0);
	});
	return Expect(waited == session && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS,
	              "background prompt fails closed after one SIGTTOU instead of spinning, status=" +
	                  std::to_string(status));
}

auto ExpectNativeTerminalEligibility() -> bool {
	ScopedFd                first_master;
	ScopedFd                first_slave;
	ScopedFd                second_master;
	ScopedFd                second_slave;
	std::array<ScopedFd, 2> pipes;
	bool                    ok = true;
	ok &= Expect(OpenPtyPair(&first_master, &first_slave),
	             "native eligibility opens interactive terminal");
	ok &= Expect(OpenPtyPair(&second_master, &second_slave),
	             "native eligibility opens mismatched terminal");
	ok &= Expect(OpenPipe(&pipes), "native eligibility opens graphical stdio substitute");
	if (!ok) {
		return false;
	}

	char const *interactive_path = ptsname(first_master.Get());
	if (!Expect(interactive_path != nullptr, "native eligibility resolves interactive terminal")) {
		return false;
	}
	const pid_t terminal_child = fork();
	if (terminal_child == 0) {
		if (setsid() < 0) {
			_exit(EXIT_FAILURE);
		}
		const int terminal_fd = open(interactive_path, O_RDWR | O_CLOEXEC);
		if (terminal_fd < 0) {
			_exit(EXIT_FAILURE);
		}
		const bool     normal            = NativePromptTerminalIsInteractive({
		    .tty    = terminal_fd,
		    .input  = terminal_fd,
		    .output = terminal_fd,
		    .error  = terminal_fd,
		});
		const bool     redirected_stdout = NativePromptTerminalIsInteractive({
		    .tty    = terminal_fd,
		    .input  = terminal_fd,
		    .output = pipes.at(1).Get(),
		    .error  = terminal_fd,
		});
		const bool     stdout_only       = NativePromptTerminalIsInteractive({
		    .tty    = terminal_fd,
		    .input  = pipes.at(0).Get(),
		    .output = terminal_fd,
		    .error  = pipes.at(1).Get(),
		});
		const bool     stderr_only       = NativePromptTerminalIsInteractive({
		    .tty    = terminal_fd,
		    .input  = pipes.at(0).Get(),
		    .output = pipes.at(1).Get(),
		    .error  = terminal_fd,
		});
		const bool     unrelated_stdio   = NativePromptTerminalIsInteractive({
		    .tty    = terminal_fd,
		    .input  = pipes.at(0).Get(),
		    .output = pipes.at(1).Get(),
		    .error  = pipes.at(1).Get(),
		});
		const bool     regular_pam_tty   = NativePromptTerminalIsInteractive({
		    .tty    = pipes.at(0).Get(),
		    .input  = terminal_fd,
		    .output = terminal_fd,
		    .error  = terminal_fd,
		});
		const unsigned failures = FailureBit(!normal, 0U) | FailureBit(!redirected_stdout, 1U) |
		                          FailureBit(!stdout_only, 2U) | FailureBit(!stderr_only, 3U) |
		                          FailureBit(unrelated_stdio, 4U) | FailureBit(regular_pam_tty, 5U);
		_exit(static_cast<int>(failures));
	}
	if (!Expect(terminal_child > 0, "native eligibility spawns terminal child")) {
		return false;
	}
	int         terminal_status = 0;
	const pid_t waited          = howdy::native::RetryOnEintr([&] -> pid_t {
		return waitpid(terminal_child, &terminal_status, 0);
	});
	ok &= Expect(waited == terminal_child, "native eligibility waits for terminal child, errno=" +
	                                           std::to_string(waited < 0 ? errno : 0));
	if (waited == terminal_child) {
		ok &= Expect(WIFEXITED(terminal_status), "native eligibility child exits normally");
		if (WIFEXITED(terminal_status)) {
			const auto failures = static_cast<unsigned>(WEXITSTATUS(terminal_status));
			ok &= Expect(failures < (1U << 6U),
			             "native eligibility child returns a valid failure mask");
			ok &=
			    Expect((failures & (1U << 0U)) == 0, "all matching descriptors retain native mode");
			ok &= Expect((failures & (1U << 1U)) == 0,
			             "redirected stdout with matching stdin/stderr retains native mode");
			ok &= Expect((failures & (1U << 2U)) == 0,
			             "matching stdout with redirected stdin/stderr retains native mode");
			ok &= Expect((failures & (1U << 3U)) == 0,
			             "matching stderr with redirected stdin/stdout retains native mode");
			ok &= Expect((failures & (1U << 4U)) == 0,
			             "unrelated standard descriptors reject native mode for fallback");
			ok &= Expect((failures & (1U << 5U)) == 0,
			             "regular-file PAM_TTY rejects native mode for fallback");
		}
	}
	ok &= Expect(!NativePromptTerminalIsInteractive({
	                 .tty    = first_slave.Get(),
	                 .input  = first_slave.Get(),
	                 .output = first_slave.Get(),
	                 .error  = first_slave.Get(),
	             }),
	             "foreground mismatch rejects native mode for fallback");
	ok &= Expect(!NativePromptTerminalIsInteractive({
	                 .tty    = first_slave.Get(),
	                 .input  = second_slave.Get(),
	                 .output = second_slave.Get(),
	                 .error  = second_slave.Get(),
	             }),
	             "different interactive descriptors reject native mode for fallback");
	ok &= Expect(!NativePromptTerminalIsInteractive({
	                 .tty    = first_slave.Get(),
	                 .input  = pipes.at(0).Get(),
	                 .output = pipes.at(1).Get(),
	                 .error  = pipes.at(1).Get(),
	             }),
	             "GDM-like unrelated stdio rejects native mode for fallback");
	return ok;
}

auto ExpectNativeTerminalAliases() -> bool {
	ScopedFd first_master;
	ScopedFd first_slave;
	ScopedFd second_master;
	ScopedFd second_slave;
	bool     ok = true;
	ok &= Expect(OpenPtyPair(&first_master, &first_slave), "native alias test opens first PTY");
	ok &= Expect(OpenPtyPair(&second_master, &second_slave), "native alias test opens second PTY");
	if (!ok) {
		return false;
	}

	char const       *first_name  = ptsname(first_master.Get());
	const std::string first_path  = first_name == nullptr ? "" : first_name;
	char const       *second_name = ptsname(second_master.Get());
	const std::string second_path = second_name == nullptr ? "" : second_name;
	ok &= Expect(first_name != nullptr && second_name != nullptr,
	             "native alias test resolves PTY paths");
	if (!ok) {
		return false;
	}

	const pid_t child = fork();
	if (child < 0) {
		return Expect(false, "native alias test spawns terminal child");
	}
	if (child == 0) {
		if (setsid() < 0) {
			_exit(EXIT_FAILURE);
		}
		const int terminal_fd = open(first_path.c_str(), O_RDWR | O_CLOEXEC);
		const int alias_fd    = open("/dev/tty", O_RDWR | O_CLOEXEC | O_NOCTTY);
		const int other_fd    = open(second_path.c_str(), O_RDWR | O_CLOEXEC | O_NOCTTY);
		if (terminal_fd < 0 || alias_fd < 0 || other_fd < 0) {
			_exit(EXIT_FAILURE);
		}

		const bool path_target_alias = NativePromptTerminalIsInteractive(
		    {.tty = terminal_fd, .input = alias_fd, .output = -1, .error = -1});
		const bool alias_target_path = NativePromptTerminalIsInteractive(
		    {.tty = alias_fd, .input = terminal_fd, .output = -1, .error = -1});
		const bool different_pty_same_session = NativePromptTerminalIsInteractive(
		    {.tty = terminal_fd, .input = other_fd, .output = -1, .error = -1});
		const unsigned failures = FailureBit(!path_target_alias, 0U) |
		                          FailureBit(!alias_target_path, 1U) |
		                          FailureBit(different_pty_same_session, 2U);
		_exit(static_cast<int>(failures));
	}

	int         status = 0;
	const pid_t waited = howdy::native::RetryOnEintr([&] -> pid_t {
		return waitpid(child, &status, 0);
	});
	ok &= Expect(waited == child, "native alias test verifies exact waitpid result");
	if (waited != child) {
		return ok;
	}
	ok &= Expect(WIFEXITED(status), "native alias test child exits normally");
	if (!WIFEXITED(status)) {
		return ok;
	}
	const auto failures = static_cast<unsigned>(WEXITSTATUS(status));
	ok &= Expect(failures < (1U << 3U), "alias child returns a valid failure mask");
	ok &= Expect((failures & (1U << 0U)) == 0, "/dev/pts target accepts /dev/tty stdio alias");
	ok &= Expect((failures & (1U << 1U)) == 0, "/dev/tty target accepts underlying PTY stdio");
	ok &= Expect((failures & (1U << 2U)) == 0, "different PTY in same process session is rejected");
	return ok;
}

namespace {
	auto NativePromptTerminalTestConv(int /*num_msg*/, const struct pam_message ** /*msgm*/,
	                                  struct pam_response **response, void *appdata_ptr) -> int {
		if (response != nullptr) {
			*response = nullptr;
		}
		return appdata_ptr == nullptr ? PAM_CONV_ERR : PAM_SUCCESS;
	}
}  // namespace

auto ExpectInvalidPamTtyIsUnavailable() -> bool {
	int                   appdata = 42;
	struct pam_conv const original_conv{
	    .conv        = NativePromptTerminalTestConv,
	    .appdata_ptr = &appdata,
	};
	pam_handle_t *pamh = nullptr;
	if (!Expect(howdy::test::PamStartForTest("howdy-native-tty-test", "test-user", &original_conv,
	                                         &pamh) == PAM_SUCCESS,
	            "invalid PAM_TTY test starts PAM handle")) {
		return false;
	}

	bool ok = true;
	{
		NativePromptConversation const conversation(howdy::pam::testing::TestThread(), pamh);
		ok &= Expect(!conversation.Available(), "missing PAM_TTY disables native prompt");
	}

	std::string path_template = "/tmp/howdy-pam-tty-XXXXXX";
	const int   regular_fd    = mkstemp(path_template.data());
	ok &= Expect(regular_fd >= 0, "regular PAM_TTY test creates temporary file");
	if (regular_fd >= 0) {
		ok &= Expect(pam_set_item(pamh, PAM_TTY, path_template.data()) == PAM_SUCCESS,
		             "regular PAM_TTY test sets PAM item");
		NativePromptConversation const conversation(howdy::pam::testing::TestThread(), pamh);
		ok &= Expect(!conversation.Available(), "regular-file PAM_TTY disables native prompt");
		ok &= Expect(close(regular_fd) == 0, "close regular PAM_TTY");
		ok &= Expect(unlink(path_template.data()) == 0, "remove regular PAM_TTY");
	}
	ok &= Expect(pam_end(pamh, PAM_SUCCESS) == PAM_SUCCESS, "end invalid PAM_TTY handle");
	return ok;
}

auto ExpectPamTtyResolution() -> bool {
	bool       ok          = true;
	const auto resolves_to = [](std::string_view pam_tty, std::string_view expected) -> bool {
		const auto target = ResolveNativePromptTty(pam_tty);
		return target.has_value() && target->path == expected;
	};

	ok &= Expect(!ResolveNativePromptTty("").has_value(), "empty PAM_TTY is rejected");
	ok &= Expect(resolves_to("/dev/null", "/dev/null"), "absolute /dev character device resolves");
	ok &= Expect(resolves_to("null", "/dev/null"), "relative PAM_TTY resolves under /dev");
	ok &= Expect(resolves_to("/dev/../dev/null", "/dev/null"),
	             "dot-dot staying in /dev canonicalizes");
	ok &= Expect(!ResolveNativePromptTty("/dev/../etc/passwd").has_value(),
	             "dot-dot escaping /dev is rejected");
	ok &=
	    Expect(!ResolveNativePromptTty("/etc/passwd").has_value(), "path outside /dev is rejected");

	{
		howdy::test::TtySymlink into_dev;
		ok &=
		    Expect(into_dev.Create("/dev/null") != nullptr, "PAM_TTY test creates symlink to /dev");
		ok &= Expect(resolves_to(into_dev.Path(), "/dev/null"),
		             "symlink outside /dev resolves to its canonical /dev target");
		howdy::test::TtySymlink out_of_dev;
		ok &= Expect(out_of_dev.Create("/etc/passwd") != nullptr,
		             "PAM_TTY test creates symlink outside /dev");
		ok &= Expect(!ResolveNativePromptTty(out_of_dev.Path()).has_value(),
		             "symlink resolving outside /dev is rejected");
	}

	return ok;
}

auto ExpectPtyResolution() -> bool {
	ScopedFd master;
	ScopedFd slave;
	if (!Expect(OpenPtyPair(&master, &slave), "PAM_TTY test opens pseudo-terminal")) {
		return false;
	}
	bool                  ok = true;
	std::array<char, 128> slave_name{};
	ok &= Expect(ttyname_r(slave.Get(), slave_name.data(), slave_name.size()) == 0,
	             "PAM_TTY test names pseudo-terminal slave");
	const auto  target = ResolveNativePromptTty(slave_name.data());
	struct stat slave_metadata{};
	ok &= Expect(target.has_value() && target->path == slave_name.data() &&
	                 fstat(slave.Get(), &slave_metadata) == 0 &&
	                 target->rdevice == slave_metadata.st_rdev,
	             "pseudo-terminal slave resolves to its character device");
	return ok;
}

auto TestPamTtyFifo() -> int {
	struct stat metadata{};
	if (lstat("/dev/shm", &metadata) != 0) {
		if (errno == ENOENT || errno == EACCES) {
			return howdy::test::Skip("/dev/shm unavailable for PAM_TTY FIFO").exit_code;
		}
		(void)Expect(false, "inspect /dev/shm for PAM_TTY FIFO");
		return 1;
	}
	if (!Expect(S_ISDIR(metadata.st_mode), "/dev/shm must be a directory") ||
	    !Expect(!ResolveNativePromptTty("/dev/shm").has_value(),
	            "directory under /dev is rejected")) {
		return 1;
	}
	std::string directory = "/dev/shm/howdy-pam-tty-XXXXXX";
	if (mkdtemp(directory.data()) == nullptr) {
		const int  error  = errno;
		const auto reason = std::string("create /dev/shm FIFO directory: ") + std::strerror(error);
		if (error == EACCES || error == EROFS) {
			return howdy::test::Skip(reason).exit_code;
		}
		(void)Expect(false, reason);
		return 1;
	}
	bool       ok   = true;
	const auto fifo = directory + "/tty";
	if (mkfifo(fifo.c_str(), 0600) == 0) {
		ok &= Expect(!ResolveNativePromptTty(fifo).has_value(),
		             "non-character node under /dev is rejected");
		ok &= Expect(unlink(fifo.c_str()) == 0, "remove PAM_TTY FIFO");
	} else {
		const int error = errno;
		if (error == EOPNOTSUPP) {
			ok &= Expect(rmdir(directory.c_str()) == 0, "remove FIFO directory");
			return howdy::test::Skip("/dev/shm does not support FIFOs", ok).exit_code;
		}
		ok &= Expect(false, std::string("create PAM_TTY FIFO: ") + std::strerror(error));
	}
	ok &= Expect(rmdir(directory.c_str()) == 0, "remove FIFO directory");
	return ok ? 0 : 1;
}

namespace {

	struct PreOpenGateFixture {
		std::string first_path;
		std::string second_path;
		int         pipe_read  = -1;
		int         pipe_write = -1;
	};

	[[noreturn]] void RunPreOpenGateChild(const PreOpenGateFixture &fixture) {
		if (setsid() < 0) {
			_exit(EXIT_FAILURE);
		}
		const int terminal_fd = open(fixture.first_path.c_str(), O_RDWR | O_CLOEXEC);
		const int alias_fd    = open("/dev/tty", O_RDWR | O_CLOEXEC | O_NOCTTY);
		const int other_fd    = open(fixture.second_path.c_str(), O_RDWR | O_CLOEXEC | O_NOCTTY);
		if (terminal_fd < 0 || alias_fd < 0 || other_fd < 0) {
			_exit(EXIT_FAILURE);
		}

		const auto first_target  = ResolveNativePromptTty(fixture.first_path);
		const auto second_target = ResolveNativePromptTty(fixture.second_path);
		const auto null_target   = ResolveNativePromptTty("/dev/null");
		const auto alias_target  = ResolveNativePromptTty("/dev/tty");
		if (!first_target.has_value() || !second_target.has_value() || !null_target.has_value() ||
		    !alias_target.has_value()) {
			_exit(EXIT_FAILURE);
		}

		const NativeStdioDescriptors non_tty_stdio{
		    .input  = fixture.pipe_read,
		    .output = fixture.pipe_write,
		    .error  = fixture.pipe_write,
		};
		const NativeStdioDescriptors closed_stdio{};
		const NativeStdioDescriptors fg_pty_stdio{
		    .input  = terminal_fd,
		    .output = fixture.pipe_write,
		    .error  = fixture.pipe_write,
		};
		const NativeStdioDescriptors fg_stderr_stdio{
		    .input  = -1,
		    .output = fixture.pipe_write,
		    .error  = terminal_fd,
		};
		const NativeStdioDescriptors fg_alias_stdio{
		    .input  = alias_fd,
		    .output = fixture.pipe_write,
		    .error  = fixture.pipe_write,
		};
		const NativeStdioDescriptors non_controlling_stdio{
		    .input  = other_fd,
		    .output = fixture.pipe_write,
		    .error  = fixture.pipe_write,
		};
		const NativeStdioDescriptors mixed_stdio{
		    .input  = other_fd,
		    .output = terminal_fd,
		    .error  = fixture.pipe_write,
		};

		const std::array checks = {
		    !NativePromptTtyMatchesForegroundStdio(*first_target, non_tty_stdio),
		    !NativePromptTtyMatchesForegroundStdio(*null_target, non_tty_stdio),
		    !NativePromptTtyMatchesForegroundStdio(*alias_target, closed_stdio),
		    !NativePromptTtyMatchesForegroundStdio(*null_target, fg_pty_stdio),
		    !NativePromptTtyMatchesForegroundStdio(*second_target, fg_pty_stdio),
		    NativePromptTtyMatchesForegroundStdio(*first_target, fg_pty_stdio),
		    NativePromptTtyMatchesForegroundStdio(*first_target, fg_stderr_stdio),
		    NativePromptTtyMatchesForegroundStdio(*alias_target, fg_pty_stdio),
		    NativePromptTtyMatchesForegroundStdio(*first_target, fg_alias_stdio),
		    !NativePromptTtyMatchesForegroundStdio(*second_target, fg_alias_stdio),
		    !NativePromptTtyMatchesForegroundStdio({}, fg_pty_stdio),
		    !NativePromptTtyMatchesForegroundStdio(*second_target, non_controlling_stdio),
		    !NativePromptTtyMatchesForegroundStdio(*alias_target, non_controlling_stdio),
		    !NativePromptTtyMatchesForegroundStdio(*second_target, mixed_stdio),
		    NativePromptTtyMatchesForegroundStdio(*first_target, mixed_stdio),
		};
		for (std::size_t index = 0; index < checks.size(); ++index) {
			if (!checks.at(index)) {
				_exit(static_cast<int>(10U + index));
			}
		}
		_exit(EXIT_SUCCESS);
	}

	[[noreturn]] void RunPreOpenBackgroundChild(const std::string &first_path) {
		if (setsid() < 0 || open(first_path.c_str(), O_RDWR | O_CLOEXEC) < 0) {
			_exit(EXIT_FAILURE);
		}
		const pid_t bg_child = fork();
		if (bg_child == 0) {
			const int  terminal_fd  = open(first_path.c_str(), O_RDWR | O_CLOEXEC | O_NOCTTY);
			const auto first_target = ResolveNativePromptTty(first_path);
			const auto alias_target = ResolveNativePromptTty("/dev/tty");
			if (setpgid(0, 0) != 0 || terminal_fd < 0 || !first_target.has_value() ||
			    !alias_target.has_value() || tcgetpgrp(terminal_fd) != getppid()) {
				_exit(EXIT_FAILURE);
			}
			const NativeStdioDescriptors bg_stdio{
			    .input  = terminal_fd,
			    .output = terminal_fd,
			    .error  = terminal_fd,
			};
			const bool rejected = !NativePromptTtyMatchesForegroundStdio(*first_target, bg_stdio) &&
			                      !NativePromptTtyMatchesForegroundStdio(*alias_target, bg_stdio);
			_exit(rejected ? EXIT_SUCCESS : EXIT_FAILURE);
		}
		int status = 0;
		if (bg_child < 0 || howdy::native::RetryOnEintr([&] -> pid_t {
			                    return waitpid(bg_child, &status, 0);
		                    }) != bg_child) {
			_exit(EXIT_FAILURE);
		}
		_exit(WIFEXITED(status) ? WEXITSTATUS(status) : EXIT_FAILURE);
	}

	[[noreturn]] void RunPreOpenConversationChild(const PreOpenGateFixture &fixture) {
		if (setsid() < 0) {
			_exit(EXIT_FAILURE);
		}
		const int terminal_fd = open(fixture.first_path.c_str(), O_RDWR | O_CLOEXEC);
		if (terminal_fd < 0 || dup2(terminal_fd, STDIN_FILENO) != STDIN_FILENO ||
		    dup2(terminal_fd, STDOUT_FILENO) != STDOUT_FILENO ||
		    dup2(terminal_fd, STDERR_FILENO) != STDERR_FILENO) {
			_exit(EXIT_FAILURE);
		}
		if (terminal_fd > STDERR_FILENO) {
			close(terminal_fd);
		}

		int                   appdata = 42;
		struct pam_conv const conv{
		    .conv        = NativePromptTerminalTestConv,
		    .appdata_ptr = &appdata,
		};
		pam_handle_t *pamh = nullptr;
		if (howdy::test::PamStartForTest("howdy-preopen-test", "test-user", &conv, &pamh) !=
		    PAM_SUCCESS) {
			_exit(EXIT_FAILURE);
		}

		const auto check_available = [&](const char *tty, bool expected) -> bool {
			if (pam_set_item(pamh, PAM_TTY, tty) != PAM_SUCCESS) {
				return false;
			}
			const NativePromptConversation conversation(howdy::pam::testing::TestThread(), pamh);
			return conversation.Available() == expected;
		};

		const bool ok = check_available("/dev/null", false) &&
		                check_available(fixture.second_path.c_str(), false) &&
		                check_available(fixture.first_path.c_str(), true) &&
		                check_available("/dev/tty", true);
		_exit(pam_end(pamh, PAM_SUCCESS) == PAM_SUCCESS && ok ? EXIT_SUCCESS : EXIT_FAILURE);
	}

}  // namespace

auto ExpectPreOpenStdioTtyGate() -> bool {
	ScopedFd                first_master;
	ScopedFd                first_slave;
	ScopedFd                second_master;
	ScopedFd                second_slave;
	std::array<ScopedFd, 2> pipes;
	bool                    ok = true;
	ok &= Expect(OpenPtyPair(&first_master, &first_slave), "pre-open gate opens first PTY");
	ok &= Expect(OpenPtyPair(&second_master, &second_slave), "pre-open gate opens second PTY");
	ok &= Expect(OpenPipe(&pipes), "pre-open gate opens non-tty pipes");
	if (!ok) {
		return false;
	}

	// ptsname() uses a single static buffer; copy the first result before calling it again.
	const char       *first_name  = ptsname(first_master.Get());
	const std::string first_path  = first_name == nullptr ? "" : first_name;
	const char       *second_name = ptsname(second_master.Get());
	const std::string second_path = second_name == nullptr ? "" : second_name;
	if (!Expect(first_name != nullptr && second_name != nullptr,
	            "pre-open gate resolves PTY paths")) {
		return false;
	}

	const PreOpenGateFixture fixture{
	    .first_path  = first_path,
	    .second_path = second_path,
	    .pipe_read   = pipes.at(0).Get(),
	    .pipe_write  = pipes.at(1).Get(),
	};

	const auto run_child = [](auto fn, const char *label) -> bool {
		const pid_t child = fork();
		if (child == 0) {
			fn();
		}
		if (!Expect(child > 0, label)) {
			return false;
		}
		int         status = 0;
		const pid_t waited = howdy::native::RetryOnEintr([&] -> pid_t {
			return waitpid(child, &status, 0);
		});
		const bool  ok_exit =
		    waited == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS;
		return Expect(ok_exit,
		              std::string(label) + " (status=" + std::to_string(status) + ", code=" +
		                  std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1) + ")");
	};

	ok &= run_child(
	    [&] -> void {
		    RunPreOpenGateChild(fixture);
	    },
	    "pre-open foreground stdio TTY gate accepts matching/alias targets and rejects "
	    "non-matching /dev character devices");
	ok &= run_child(
	    [&] -> void {
		    RunPreOpenBackgroundChild(fixture.first_path);
	    },
	    "pre-open foreground stdio TTY gate rejects background process group");
	ok &= run_child(
	    [&] -> void {
		    RunPreOpenConversationChild(fixture);
	    },
	    "NativePromptConversation rejects /dev/null and mismatched PTY while accepting matching "
	    "PTY and /dev/tty");
	return ok;
}
