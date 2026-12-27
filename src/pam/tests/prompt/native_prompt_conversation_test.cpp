#include "module/caller_thread.hpp"
#include "pam_test/pam_test_support.hpp"
#include "pam_test/prompt/native_prompt_test_groups.hpp"
#include "pam_test/prompt/native_prompt_test_support.hpp"
#include "pam_testing/caller_thread.hpp"
#include "prompt/conversation_restore.hpp"
#include "prompt/native_prompt_conversation.hpp"
#include "support/eintr.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#include <security/pam_appl.h>

#include <sys/poll.h>
#include <sys/types.h>
#include <sys/wait.h>

using howdy::test::Expect;

namespace {
	auto ExpectIsolated(bool (*scenario)(), const std::string &message) -> bool {
		const auto child_pid = fork();
		if (!Expect(child_pid >= 0, message + ": child spawned")) {
			return false;
		}
		if (child_pid == 0) {
			_exit(scenario() ? EXIT_SUCCESS : EXIT_FAILURE);
		}

		int status = 0;
		for (int attempt = 0; attempt < 500; ++attempt) {
			const auto waited = waitpid(child_pid, &status, WNOHANG);
			if (waited == child_pid) {
				return Expect(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS,
				              message + ": child succeeds");
			}
			if (waited < 0 && errno != EINTR) {
				return Expect(false, message + ": waitpid failed, errno=" + std::to_string(errno));
			}
			(void)poll(nullptr, 0, 10);
		}

		(void)kill(child_pid, SIGTERM);
		for (int attempt = 0; attempt < 100; ++attempt) {
			const auto waited = waitpid(child_pid, &status, WNOHANG);
			if (waited == child_pid) {
				return Expect(false, message + ": child exceeded timeout and was terminated");
			}
			if (waited < 0 && errno != EINTR) {
				return Expect(
				    false, message + ": termination wait failed, errno=" + std::to_string(errno));
			}
			(void)poll(nullptr, 0, 10);
		}

		(void)kill(child_pid, SIGKILL);
		const auto waited = howdy::native::RetryOnEintr([&] -> pid_t {
			return waitpid(child_pid, &status, 0);
		});
		return Expect(waited == child_pid, message + ": timed-out child reaped") &&
		       Expect(false, message + ": child exceeded timeout and required SIGKILL");
	}

	auto NativePromptTestConv(int /*num_msg*/, const struct pam_message ** /*msgm*/,
	                          struct pam_response **response, void *appdata_ptr) -> int {
		if (response != nullptr) {
			*response = nullptr;
		}
		return appdata_ptr == nullptr ? PAM_CONV_ERR : PAM_SUCCESS;
	}

	struct LifecycleOperationContext {
		int                throw_mode = 0;
		std::array<int, 3> pam_set_results{{PAM_SUCCESS, PAM_SUCCESS, PAM_SUCCESS}};
		int                pam_set_calls = 0;
		struct pam_conv    last_pam_conversation{};
	};

	void NativePromptInjectedPostMessage(void *context) {
		const auto &operations = *static_cast<LifecycleOperationContext *>(context);
		if (operations.throw_mode == 1) {
			throw std::runtime_error("simulated dispatch failure");
		}
		if (operations.throw_mode == 2) {
			howdy::test::ThrowNonStandardExceptionForTest();
		}
	}

	auto InjectedSetPamItem(void                                                 *context,
	                        [[maybe_unused]] const howdy::pam::CallerThreadToken &token,
	                        pam_handle_t * /*pamh*/, int item_type, const void *item) -> int {
		auto &operations = *static_cast<LifecycleOperationContext *>(context);
		if (item_type == PAM_CONV && item != nullptr) {
			operations.last_pam_conversation = *static_cast<const struct pam_conv *>(item);
		}
		const auto index = static_cast<std::size_t>(operations.pam_set_calls++);
		return index < operations.pam_set_results.size() ? operations.pam_set_results.at(index)
		                                                 : PAM_SYSTEM_ERR;
	}

	auto CreateLifecycleConversation(NativePromptConversationTestAccess::Descriptors descriptors,
	                                 LifecycleOperationContext *operations = nullptr)
	    -> std::unique_ptr<NativePromptConversation> {
		return CreateConversation(std::move(descriptors),
		                          operations == nullptr
		                              ? NativePromptConversationTestAccess::Operations{}
									  : NativePromptConversationTestAccess::Operations{
		                                    .context      = operations,
		                                    .post_message = NativePromptInjectedPostMessage,
		                                    .set_pam_item = InjectedSetPamItem,
		                                });
	}
}  // namespace

auto ExpectDispatchRejectsInvalidState() -> bool {
	bool ok = true;

	const struct pam_message message = {
	    .msg_style = PAM_TEXT_INFO,
	    .msg       = "notice",
	};
	const struct pam_message *message_ptr = &message;
	auto                     *responses   = howdy::test::PamResponseSentinelForTest();

	ok &= Expect(NativePromptConversationTestAccess::Dispatch(1, &message_ptr, &responses,
	                                                          nullptr) == PAM_CONV_ERR,
	             "dispatch rejects null appdata");
	ok &= Expect(responses == nullptr, "dispatch clears response on null appdata");
	ok &= Expect(NativePromptConversationTestAccess::Dispatch(1, &message_ptr, nullptr, nullptr) ==
	                 PAM_CONV_ERR,
	             "dispatch rejects null response pointer");

	auto const conversation = CreateConversation({});
	responses               = howdy::test::PamResponseSentinelForTest();
	ok &= Expect(NativePromptConversationTestAccess::Dispatch(0, &message_ptr, &responses,
	                                                          conversation.get()) == PAM_CONV_ERR,
	             "dispatch rejects zero message count");
	ok &= Expect(responses == nullptr, "zero-message dispatch clears response");
	const struct pam_message *null_message = nullptr;
	responses                              = howdy::test::PamResponseSentinelForTest();
	ok &= Expect(NativePromptConversationTestAccess::Dispatch(1, &null_message, &responses,
	                                                          conversation.get()) == PAM_CONV_ERR,
	             "dispatch rejects null message entry");
	ok &= Expect(responses == nullptr, "dispatch clears response for null message entry");

	return ok;
}

auto ExpectOriginalConversationRestored() -> bool {
	bool ok = true;

	ScopedFd                master_fd;
	ScopedFd                slave_fd;
	std::array<ScopedFd, 2> abort_pipe;
	ok &= Expect(OpenPtyPair(&master_fd, &slave_fd), "restore test opens pseudo terminal");
	ok &= Expect(OpenPipe(&abort_pipe), "restore test creates abort pipe");
	if (!ok) {
		return false;
	}

	int                   appdata = 42;
	struct pam_conv const original_conv{
	    .conv        = NativePromptTestConv,
	    .appdata_ptr = &appdata,
	};
	pam_handle_t *pamh = nullptr;
	if (howdy::test::PamStartForTest("howdy-native-test", "test-user", &original_conv, &pamh) !=
	        PAM_SUCCESS ||
	    pamh == nullptr) {
		return Expect(false, "restore test starts PAM handle");
	}

	{
		NativePromptConversation conversation(howdy::pam::testing::TestThread(), pamh);
		NativePromptConversationTestAccess::ReplaceDescriptors(
		    conversation, {
		                      .tty_fd         = std::move(slave_fd),
		                      .abort_read_fd  = std::move(abort_pipe.at(0)),
		                      .abort_write_fd = std::move(abort_pipe.at(1)),
		                  });
		ok &= Expect(conversation.Available(), "restore test native prompt is available");
		ok &= Expect(conversation.Install(howdy::pam::testing::TestThread()) == PAM_SUCCESS,
		             "restore test installs native conversation");
		ok &= Expect(conversation.RestoreOriginal(howdy::pam::testing::TestThread()) ==
		                 howdy::pam::ConversationRestoreResult::kOriginalRestored,
		             "restore test restores original conversation");
	}

	const void *restored_item = nullptr;
	ok &= Expect(pam_get_item(pamh, PAM_CONV, &restored_item) == PAM_SUCCESS,
	             "restore test reads PAM conversation");
	const auto *restored_conv = static_cast<const struct pam_conv *>(restored_item);
	ok &= Expect(restored_conv != nullptr, "restore test returns restored PAM conversation");
	ok &= Expect(restored_conv != nullptr && restored_conv->conv == original_conv.conv,
	             "restore test restores original PAM conversation callback");
	ok &=
	    Expect(restored_conv != nullptr && restored_conv->appdata_ptr == original_conv.appdata_ptr,
		       "restore test restores original PAM conversation appdata");
	ok &= Expect(pam_end(pamh, PAM_SUCCESS) == PAM_SUCCESS, "end restore test PAM handle");
	return ok;
}

auto ExpectRestoreHandlesNullPam() -> bool {
	bool                    ok = true;
	ScopedFd                master_fd;
	ScopedFd                slave_fd;
	std::array<ScopedFd, 2> abort_pipe;

	ok &= Expect(OpenPtyPair(&master_fd, &slave_fd), "null restore test opens pseudo terminal");
	ok &= Expect(OpenPipe(&abort_pipe), "null restore test creates abort pipe");
	if (!ok) {
		return false;
	}

	auto conversation = CreateConversation({
	    .tty_fd         = std::move(slave_fd),
	    .abort_read_fd  = std::move(abort_pipe.at(0)),
	    .abort_write_fd = std::move(abort_pipe.at(1)),
	});
	NativePromptConversationTestAccess::SetInstalled(*conversation, true);
	const auto result = conversation->RestoreOriginal(howdy::pam::testing::TestThread());
	ok &= Expect(!NativePromptConversationTestAccess::Installed(*conversation),
	             "null PAM restore clears installed state");
	ok &= Expect(result == howdy::pam::ConversationRestoreResult::kUnsafe,
	             "null PAM restore reports unsafe detachment");
	return ok;
}

auto ExpectRestoreResult(std::array<int, 3>                    pam_set_results,
                         howdy::pam::ConversationRestoreResult expected, const std::string &message)
    -> bool {
	LifecycleOperationContext operations{.pam_set_results = pam_set_results};
	auto                      conversation = CreateLifecycleConversation({}, &operations);
	NativePromptConversationTestAccess::SetPamHandle(*conversation,
	                                                 howdy::test::OpaquePamHandleForTest());
	NativePromptConversationTestAccess::SetInstalled(*conversation, true);
	const struct pam_conv override =
	    NativePromptConversationTestAccess::OverrideConversation(*conversation);
	const auto result = conversation->RestoreOriginal(howdy::pam::testing::TestThread());
	bool       ok     = Expect(result == expected, message + ": explicit restore result");
	const int  calls_before_destruction = operations.pam_set_calls;
	conversation.reset();
	ok &= Expect(operations.pam_set_calls == calls_before_destruction,
	             message + ": destructor performs no PAM operation");

	if (expected == howdy::pam::ConversationRestoreResult::kUnsafe) {
		const struct pam_message  message_item{.msg_style = PAM_TEXT_INFO, .msg = "late"};
		const struct pam_message *message_ptr = &message_item;
		auto                     *response    = howdy::test::PamResponseSentinelForTest();
		ok &=
		    Expect(override.conv(1, &message_ptr, &response, override.appdata_ptr) == PAM_CONV_ERR,
			       message + ": retained callback fails closed after object destruction");
		ok &= Expect(response == nullptr,
		             message + ": retained callback clears response after destruction");
	} else if (expected == howdy::pam::ConversationRestoreResult::kFailClosedInstalled) {
		const struct pam_message  message_item{.msg_style = PAM_TEXT_INFO, .msg = "late"};
		const struct pam_message *message_ptr = &message_item;
		auto                     *response    = howdy::test::PamResponseSentinelForTest();
		ok &= Expect(operations.last_pam_conversation.conv(
		                 1, &message_ptr, &response,
		                 operations.last_pam_conversation.appdata_ptr) == PAM_CONV_ERR,
		             message + ": installed static callback fails closed after destruction");
		ok &= Expect(response == nullptr, message + ": installed static callback clears response");
	}
	return ok;
}

auto ExpectDispatchThrowCleanup(int throw_mode, const std::string &message) -> bool {
	bool                    ok = true;
	ScopedFd                master_fd;
	ScopedFd                slave_fd;
	std::array<ScopedFd, 2> abort_pipe;

	ok &= Expect(OpenPtyPair(&master_fd, &slave_fd), message + ": opens pseudo terminal");
	ok &= Expect(OpenPipe(&abort_pipe), message + ": creates abort pipe");
	if (!ok) {
		return false;
	}

	LifecycleOperationContext operations{.throw_mode = throw_mode};
	auto                      conversation = CreateLifecycleConversation(
	    {
	        .tty_fd         = std::move(slave_fd),
	        .abort_read_fd  = std::move(abort_pipe.at(0)),
	        .abort_write_fd = std::move(abort_pipe.at(1)),
	    },
	    &operations);

	const struct pam_message prompt = {
	    .msg_style = PAM_PROMPT_ECHO_OFF,
	    .msg       = "Password: ",
	};
	const struct pam_message *prompt_ptr = &prompt;
	auto                     *responses  = howdy::test::PamResponseSentinelForTest();
	const struct pam_message  notice{.msg_style = PAM_TEXT_INFO, .msg = "foreign thread"};
	const struct pam_message *notice_ptr     = &notice;
	int                       foreign_result = PAM_SUCCESS;
	std::jthread              foreign_caller([&] -> void {
		foreign_result = NativePromptConversationTestAccess::Dispatch(1, &notice_ptr, &responses,
		                                                              conversation.get());
	});
	foreign_caller.join();
	ok &= Expect(foreign_result == PAM_CONV_ERR && responses == nullptr,
	             message + ": foreign-thread dispatch fails closed");
	if (foreign_result == PAM_SUCCESS && responses != nullptr) {
		std::free(responses);
	}

	bool         terminal_ok = false;
	std::jthread terminal_peer([&] -> void {
		std::array<char, 64> prompt_buffer{};
		const auto           prompt_bytes = ReadWithTimeout(
		    master_fd.Get(), {.data = prompt_buffer.data(), .size = prompt_buffer.size()},
		    kPromptReadTimeoutMs);
		constexpr std::array<char, 7> password{'s', 'e', 'c', 'r', 'e', 't', '\n'};
		terminal_ok =
		    prompt_bytes > 0 && write(master_fd.Get(), password.data(), password.size()) ==
		                            static_cast<ssize_t>(password.size());
		if (!terminal_ok) {
			conversation->RequestAbort();
		}
	});
	const int    dispatch_result = NativePromptConversationTestAccess::Dispatch(
	    1, &prompt_ptr, &responses, conversation.get());
	terminal_peer.join();
	ok &= Expect(terminal_ok, message + ": terminal exchanges the prompt and response");

	ok &= Expect(dispatch_result == PAM_CONV_ERR, message + ": dispatch fails closed");
	ok &= Expect(responses == nullptr, message + ": dispatch resets response");

	if (responses != nullptr) {
		std::free(responses);
	}
	return ok;
}

auto ExpectDestroyedInstalledNativeWrapperFailsClosed() -> bool {
	auto conversation = CreateConversation({});
	NativePromptConversationTestAccess::SetInstalled(*conversation, true);
	const auto installed = NativePromptConversationTestAccess::OverrideConversation(*conversation);
	conversation.reset();
	const struct pam_message  message{.msg_style = PAM_TEXT_INFO, .msg = "late"};
	const struct pam_message *message_ptr = &message;
	auto                     *response    = howdy::test::PamResponseSentinelForTest();
	const int result = installed.conv(1, &message_ptr, &response, installed.appdata_ptr);
	return Expect(result == PAM_CONV_ERR, "destroyed installed native wrapper fails closed") &&
	       Expect(response == nullptr, "destroyed installed native wrapper clears response");
}

auto main(int argc, char **argv) -> int {
	bool ok = true;
	if (argc == 1) {
		ok &= ExpectDispatchRejectsInvalidState();
		ok &= ExpectDestroyedInstalledNativeWrapperFailsClosed();
		ok &= ExpectIsolated(AbortPipeCreationFailureIsTransactional,
		                     "abort pipe creation failure is transactional");
		ok &= ExpectIsolated(AbortPipeFirstNormalizationFailureIsTransactional,
		                     "abort pipe read normalization failure is transactional");
		ok &= ExpectIsolated(AbortPipeSecondNormalizationFailureIsTransactional,
		                     "abort pipe write normalization failure is transactional");
		ok &= ExpectInvalidPamTtyIsUnavailable();
		ok &= ExpectPamTtyResolution();
		ok &= ExpectNativePromptInputEdges();
		ok &= ExpectRestoreResult({PAM_SUCCESS, PAM_SUCCESS, PAM_SUCCESS},
		                          howdy::pam::ConversationRestoreResult::kOriginalRestored,
		                          "original conversation restoration");
		ok &= ExpectRestoreResult({PAM_SYSTEM_ERR, PAM_SUCCESS, PAM_SUCCESS},
		                          howdy::pam::ConversationRestoreResult::kFailClosedInstalled,
		                          "fail-closed restoration fallback");
		ok &= ExpectRestoreResult({PAM_SYSTEM_ERR, PAM_SYSTEM_ERR, PAM_SUCCESS},
		                          howdy::pam::ConversationRestoreResult::kUnsafe,
		                          "unsafe restoration fallback");
		return ok ? 0 : 1;
	}
	if (argc != 2) {
		return 1;
	}
	const std::string_view mode(std::span(argv, 2U).back());
	if (mode == "--fifo") {
		return TestPamTtyFifo();
	}
	if (mode != "--pty" && mode != "--terminal" && mode != "--tty-alias") {
		return 1;
	}
	if (const int status = CheckTerminalPrerequisite(mode == "--tty-alias"); status != 0) {
		return status;
	}
	if (mode == "--tty-alias") {
		ok &= ExpectNativeTerminalAliases();
		ok &= ExpectPreOpenStdioTtyGate();
	} else if (mode == "--terminal") {
		ok &= ExpectNativeTerminalEligibility();
		ok &= ExpectIsolated(ClosedStdinPreservedWithTerminalStdout,
		                     "closed stdin remains closed with terminal stdout");
		ok &= ExpectIsolated(ClosedStdoutPreservedWithTerminalStdin,
		                     "closed stdout remains closed with terminal stdin");
		ok &= ExpectIsolated(ClosedStderrPreservedWithTerminalStdin,
		                     "closed stderr remains closed with terminal stdin");
		ok &= ExpectIsolated(ClosedStdinStdoutPreservedWithTerminalStderr,
		                     "closed stdin and stdout remain closed with terminal stderr");
		ok &= ExpectIsolated(ClosedAllStdioRemainClosed,
		                     "all closed stdio remains closed and native stays unavailable");
		ok &= ExpectIsolated(TtyNormalizationFailurePreservesClosedStdin,
		                     "PAM_TTY normalization failure preserves closed stdin");
		ok &= ExpectIsolated(TtySymlinkIntoDevIsCanonicalized,
		                     "PAM_TTY symlink into /dev is canonicalized and stays available");
		ok &= ExpectBackgroundTerminalSetupDoesNotSpin();
	} else {
		ok &= ExpectPtyResolution();
		ok &= ExpectCtrlCAbortsPromptAndRestoresTerminal();
		ok &= ExpectOriginalConversationRestored();
		ok &= ExpectIsolated(ExpectAbortRequestUnblocksWithoutPipeWakeup, "abort wake test");
		ok &= ExpectPromptInputAfterPriorAbortFailsClosed();
		ok &= ExpectIsolated(ExpectPtyHangupAbortsPrompt, "PTY hangup test");
		ok &= ExpectPollEintrWithoutAbortDoesNotAbortPrompt();
		ok &= ExpectPollEintrWithAbortFailsClosed();
		ok &= ExpectReadEintrRetriesAndAcceptsInput();
		ok &= ExpectReadEintrWithAbortFailsClosed();
		ok &= ExpectReadZeroAbortsPrompt();
		ok &= ExpectReadEagainRetriesAndAcceptsInput();
		ok &= ExpectReadEagainWithAbortFailsClosed();
		ok &= ExpectRestoreEintrRetriesAndRestores();
		ok &= ExpectNativeMessageStyles();
		ok &= ExpectKernelLineEditing();
		ok &= ExpectAbortDuringStoppedOutputDoesNotHang();
		ok &= ExpectOversizedPromptFailsClosed();
		ok &= ExpectRestoreFailureFailsClosed();
		ok &= ExpectPromptExceptionRestoresTerminalAndRecordsRestoreFailure();
		ok &= ExpectRestoreHandlesNullPam();
		ok &= ExpectDispatchThrowCleanup(1, "std exception after response allocation");
		ok &= ExpectDispatchThrowCleanup(2, "unknown exception after response allocation");
	}
	return ok ? 0 : 1;
}
