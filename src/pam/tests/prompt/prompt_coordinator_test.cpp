#include "module/caller_thread.hpp"
#include "pam_catalog/pam_option_catalog.hpp"
#include "pam_test/pam_test_support.hpp"
#include "pam_test/prompt/prompt_coordinator_fake.hpp"
#include "pam_test/prompt/prompt_coordinator_test_access.hpp"
#include "pam_test/prompt/prompt_coordinator_test_groups.hpp"
#include "pam_test/support/process_test_support.hpp"
#include "pam_testing/caller_thread.hpp"
#include "prompt/conversation_restore.hpp"
#include "prompt/observed_prompt_conversation.hpp"
#include "prompt/prompt_coordinator.hpp"
#include "protocol/compare_exit.hpp"
#include "support/process_status.hpp"
#include "test_support.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>

#include <signal.h>
#include <string.h>
#include <unistd.h>

#include <security/pam_appl.h>

#include <sys/syscall.h>
#include <sys/wait.h>

namespace {
	using howdy::pam::PromptCoordinator;
	using howdy::pam::PromptCoordinatorDecision;
	using howdy::pam::PromptCoordinatorTimeout;
	using howdy::pam::Workaround;
	using howdy::test::Expect;
	using howdy::test::process::ChildReaped;
	using howdy::test::process::SpawnBlockedChild;
	using howdy::test::process::SpawnChild;
	using howdy::test::prompt_coordinator::CompareExit;
	using howdy::test::prompt_coordinator::FakeContext;
	using howdy::test::prompt_coordinator::FakePromptSubmitter;
	using howdy::test::prompt_coordinator::MakeCompareRequest;
	using howdy::test::prompt_coordinator::Timeout;
	using howdy::test::prompt_coordinator::WaitForCompare;
	using std::chrono_literals::operator""ms;
	using std::chrono_literals::operator""s;

	struct StrictConversationState {
		std::thread::id   caller_thread;
		std::atomic<bool> active{false};
		std::atomic<bool> wrong_thread{false};
		std::atomic<bool> overlapping{false};
		std::atomic<int>  calls{0};
	};

	struct PromptEntryState {
		FakeContext      *context = nullptr;
		std::atomic<int>  submission_count_seen{-1};
		std::atomic<bool> original_called{false};
	};

	struct ObservedWrapperState {
		int  original_calls = 0;
		int  observed_calls = 0;
		bool throw_observer = false;
	};

	auto BatchConversation(int num_msg, const struct pam_message **messages,
	                       struct pam_response **response, void *appdata_ptr) -> int {
		if (response != nullptr) {
			*response = nullptr;
		}
		auto *state = static_cast<ObservedWrapperState *>(appdata_ptr);
		if (state == nullptr || response == nullptr || num_msg != 2 || messages == nullptr) {
			return PAM_CONV_ERR;
		}
		++state->original_calls;
		auto *responses = static_cast<struct pam_response *>(
		    calloc(static_cast<std::size_t>(num_msg), sizeof(struct pam_response)));
		if (responses == nullptr) {
			return PAM_BUF_ERR;
		}
		auto const response_view   = std::span(responses, std::size_t{2});
		response_view.front().resp = strdup("user");
		response_view.back().resp  = strdup("secret");
		if (response_view.front().resp == nullptr || response_view.back().resp == nullptr) {
			std::free(response_view.front().resp);
			std::free(response_view.back().resp);
			std::free(responses);
			return PAM_BUF_ERR;
		}
		*response = responses;
		return PAM_SUCCESS;
	}

	void ObserveSecretPrompt(void *context) {
		auto &state = *static_cast<ObservedWrapperState *>(context);
		++state.observed_calls;
		if (state.throw_observer) {
			throw std::runtime_error("observer failure");
		}
	}

	auto BlockingPasswordConversation(int num_msg, const struct pam_message **messages,
	                                  struct pam_response **response, void *appdata_ptr) -> int {
		if (response != nullptr) {
			*response = nullptr;
		}
		auto *state = static_cast<PromptEntryState *>(appdata_ptr);
		if (state == nullptr || state->context == nullptr || response == nullptr || num_msg != 1 ||
		    messages == nullptr) {
			return PAM_CONV_ERR;
		}
		const auto *message = std::span(messages, std::size_t{1}).front();
		if (message == nullptr || message->msg_style != PAM_PROMPT_ECHO_OFF) {
			return PAM_CONV_ERR;
		}
		state->original_called = true;
		state->context->token_condition.notify_all();

		std::unique_lock<std::mutex> lock(state->context->token_mutex);
		if (!state->context->token_condition.wait_for(lock, 1s, [state] -> bool {
			    return state->context->prompt_submissions.load() == 1;
		    })) {
			return PAM_CONV_ERR;
		}
		state->submission_count_seen = state->context->prompt_submissions.load();
		auto *responses =
		    static_cast<struct pam_response *>(calloc(1, sizeof(struct pam_response)));
		if (responses == nullptr) {
			return PAM_BUF_ERR;
		}
		auto const response_view   = std::span(responses, std::size_t{1});
		response_view.front().resp = strdup("password");
		if (response_view.front().resp == nullptr) {
			std::free(responses);
			return PAM_BUF_ERR;
		}
		*response = responses;
		return PAM_SUCCESS;
	}

	auto CreateProductionSecretPromptConversation(void * /*context*/,
	                                              const howdy::pam::CallerThreadToken &token,
	                                              pam_handle_t                        *pamh,
	                                              howdy::pam::SecretPromptObserver     observer)
	    -> std::unique_ptr<howdy::pam::SecretPromptConversation> {
		return std::make_unique<howdy::pam::ObservedPromptConversation>(token, pamh, observer);
	}

	auto StrictConversation(int num_msg, const struct pam_message **messages,
	                        struct pam_response **response, void *appdata_ptr) -> int {
		if (response != nullptr) {
			*response = nullptr;
		}
		auto *state = static_cast<StrictConversationState *>(appdata_ptr);
		if (state == nullptr || response == nullptr || num_msg <= 0 || messages == nullptr) {
			return PAM_CONV_ERR;
		}
		if (std::this_thread::get_id() != state->caller_thread) {
			state->wrong_thread = true;
			return PAM_CONV_ERR;
		}
		if (state->active.exchange(true)) {
			state->overlapping = true;
			return PAM_CONV_ERR;
		}
		++state->calls;

		auto *responses = static_cast<struct pam_response *>(
		    calloc(static_cast<std::size_t>(num_msg), sizeof(struct pam_response)));
		if (responses == nullptr) {
			state->active = false;
			return PAM_BUF_ERR;
		}
		const auto  message_view    = std::span(messages, static_cast<std::size_t>(num_msg));
		auto const  response_view   = std::span(responses, static_cast<std::size_t>(num_msg));
		auto        response_it     = response_view.begin();
		std::size_t allocated_count = 0;
		for (const auto *message : message_view) {
			if (message == nullptr || (message->msg_style != PAM_PROMPT_ECHO_OFF &&
			                           message->msg_style != PAM_PROMPT_ECHO_ON)) {
				for (auto const &allocated : response_view.first(allocated_count)) {
					std::free(allocated.resp);
				}
				std::free(responses);
				state->active = false;
				return PAM_CONV_ERR;
			}
			auto &current_response = *response_it;
			current_response.resp  = strdup("password");
			if (current_response.resp == nullptr) {
				for (auto const &allocated : response_view.first(allocated_count)) {
					std::free(allocated.resp);
				}
				std::free(responses);
				state->active = false;
				return PAM_BUF_ERR;
			}
			++allocated_count;
			++response_it;
		}
		*response     = responses;
		state->active = false;
		return PAM_SUCCESS;
	}

	auto TestInvalidHardTimeoutFailsClosed() -> bool {
		bool ok = true;
		for (const auto timeout : {std::chrono::milliseconds::zero(), -1ms}) {
			ok &= Expect(!PromptCoordinatorTimeout::Create(timeout).has_value(),
			             "nonpositive hard timeout is rejected");
		}
		ok &= Expect(PromptCoordinatorTimeout::Create(1ms).has_value(),
		             "positive hard timeout is accepted");
		return ok;
	}

	auto TestCompareWinsWithoutPasswordPrompt() -> bool {
		FakeContext context;
		const auto  child_pid = SpawnChild(EXIT_SUCCESS);
		if (!Expect(child_pid > 0, "compare-winner child spawned")) {
			return false;
		}
		context.next_child_pid = child_pid;

		PromptCoordinator coordinator(nullptr, Workaround::kOff, false, false, Operations(&context),
		                              Timeout());
		const auto        result =
		    coordinator.Run(howdy::pam::testing::TestThread(), MakeCompareRequest());
		const bool reaped = ChildReaped(child_pid);
		return Expect(result.decision == PromptCoordinatorDecision::kHowdyResult,
		              "compare winner returns Howdy result") &&
		       Expect(context.spawn_calls == 1 && context.spawned_pid == child_pid,
		              "compare winner spawns child once") &&
		       Expect(result.compare_status == 0,
		              "compare winner preserves exact successful wait status") &&
		       Expect(context.wait_calls == 1 && context.waited_pid == child_pid,
		              "compare winner waits once for child") &&
		       Expect(context.auth_token_calls == 0,
		              "compare winner does not request disabled password") &&
		       Expect(context.terminate_calls == 0, "compare winner does not terminate child") &&
		       Expect(reaped, "compare winner reaps child");
	}

	auto TestPamWins() -> bool {
		FakeContext context;
		context.run_thread   = std::this_thread::get_id();
		const auto child_pid = SpawnChild(EXIT_SUCCESS, std::chrono::seconds(2));
		if (!Expect(child_pid > 0, "PAM-winner child spawned")) {
			return false;
		}
		context.next_child_pid = child_pid;

		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout());
		const auto        result =
		    coordinator.Run(howdy::pam::testing::TestThread(), MakeCompareRequest());
		const bool reaped = ChildReaped(child_pid);
		return Expect(result.decision == PromptCoordinatorDecision::kPamResult,
		              "PAM winner returns PAM result") &&
		       Expect(context.spawn_calls == 1 && context.spawned_pid == child_pid,
		              "PAM winner spawns child once") &&
		       Expect(context.wait_calls == 1 && context.waited_pid == child_pid,
		              "PAM winner waits for spawned child") &&
		       Expect(result.pam_status == PAM_SUCCESS, "PAM winner preserves PAM success") &&
		       Expect(context.preflight_calls == 1, "PAM winner runs input preflight once") &&
		       Expect(context.auth_token_calls == 1, "PAM winner requests token once") &&
		       Expect(context.auth_token_thread == context.run_thread,
		              "PAM winner requests token on run caller thread") &&
		       Expect(context.wait_thread != context.run_thread,
		              "PAM winner waits for compare on worker thread") &&

		       Expect(context.terminate_calls == 1 && context.terminated_pid == child_pid,
		              "PAM winner terminates compare child once") &&
		       Expect(reaped, "PAM winner reaps compare child");
	}

	auto TestPasswordCallReturnedBeforePromptSubmissionSuppressesSubmission() -> bool {
		FakeContext       context;
		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout());
		howdy::pam::PromptCoordinatorTestAccess::PrepareClaimedSubmission(
		    coordinator, std::make_unique<FakePromptSubmitter>(&context));
		howdy::pam::PromptCoordinatorTestAccess::PublishPasswordCallReturned(coordinator);
		howdy::pam::PromptCoordinatorTestAccess::SubmitPromptForGenerations(coordinator);

		return Expect(context.prompt_submissions == 0,
		              "password_call_returned suppresses claimed prompt submission before "
		              "submission attempt") &&
		       Expect(!context.submission_finished,
		              "suppressed prompt submission never reaches prompt submitter");
	}

	auto TestPromptSubmissionStartedBeforePasswordReturnAllowsOneAttempt() -> bool {
		FakeContext context{
		    .block_token_until_release    = true,
		    .block_submission_after_start = true,
		};
		const auto child_pid = SpawnChild(EXIT_SUCCESS);
		if (!Expect(child_pid > 0, "submission-before-return child spawned")) {
			return false;
		}
		context.next_child_pid = child_pid;

		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout());
		context.coordinator_for_submission = &coordinator;
		howdy::pam::PromptCoordinatorResult result;
		std::thread                         run_thread([&] -> void {
			result = coordinator.Run(howdy::pam::testing::TestThread(), MakeCompareRequest());
		});

		bool ok = Expect(WaitForSubmissionReady(context, 1s),
		                 "in-flight prompt submission begins before password returns");
		{
			std::scoped_lock const lock(context.token_mutex);
			context.release_token = true;
		}
		context.token_condition.notify_all();
		{
			std::unique_lock<std::mutex> lock(context.token_mutex);
			ok &= Expect(context.token_condition.wait_for(lock, 1s,
			                                              [&context] -> bool {
				                                              return context.token_returned.load();
			                                              }),
			             "password call completes during prompt submission");
		}
		ok &= Expect(
		    howdy::pam::PromptCoordinatorTestAccess::WaitForPasswordCallReturned(coordinator, 1s),
		    "password_call_returned does not wait for blocked prompt submitter");
		ok &= Expect(!context.submission_finished,
		             "blocked prompt submission has started but not finished");
		ReleaseSubmission(context);
		run_thread.join();

		return ok &&
		       Expect(context.submission_started_before_password_return,
		              "prompt_submission_started before password_call_returned") &&
		       Expect(context.prompt_submissions == 1,
		              "in-flight submission attempt occurs once") &&
		       Expect(context.submission_finished, "prompt submission finishes after release") &&
		       Expect(result.decision == PromptCoordinatorDecision::kHowdyResult,
		              "submission-before-return preserves compare winner") &&
		       Expect(ChildReaped(child_pid), "submission-before-return child is reaped");
	}

	auto TestPromptGenerationRolloverRetriesCanceledClaim() -> bool {
		FakeContext       context;
		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout(5s));
		howdy::pam::PromptCoordinatorTestAccess::PrepareClaimedSubmission(
		    coordinator, std::make_unique<FakePromptSubmitter>(&context));
		howdy::pam::PromptCoordinatorTestAccess::ClosePromptGeneration(coordinator, 1);
		std::jthread worker([&coordinator] -> void {
			howdy::pam::PromptCoordinatorTestAccess::SubmitPromptForGenerations(coordinator);
		});
		const auto   generation =
		    howdy::pam::PromptCoordinatorTestAccess::BeginPromptGeneration(coordinator);
		const bool submission_completed = WaitForSubmissionFinished(context, 1s);
		if (!submission_completed) {
			howdy::pam::PromptCoordinatorTestAccess::RequestShutdown(coordinator);
		}
		worker.join();
		return Expect(generation == 2, "later secret prompt receives new generation") &&
		       Expect(submission_completed, "canceled claim retries on later prompt generation") &&
		       Expect(context.prompt_submissions == 1,
		              "generation rollover makes exactly one submission attempt");
	}

	auto TestPasswordReturnBetweenGenerationsPreventsRetry() -> bool {
		FakeContext       context;
		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout(5s));
		howdy::pam::PromptCoordinatorTestAccess::PrepareClaimedSubmission(
		    coordinator, std::make_unique<FakePromptSubmitter>(&context));
		howdy::pam::PromptCoordinatorTestAccess::ClosePromptGeneration(coordinator, 1);
		howdy::pam::PromptCoordinatorTestAccess::PublishPasswordCallReturned(coordinator);
		const auto generation =
		    howdy::pam::PromptCoordinatorTestAccess::BeginPromptGeneration(coordinator);
		howdy::pam::PromptCoordinatorTestAccess::SubmitPromptForGenerations(coordinator);
		return Expect(generation == 0, "password return rejects later prompt generation") &&
		       Expect(context.prompt_submissions == 0,
		              "password return between generations suppresses prompt submission retry");
	}

	auto TestShutdownBetweenGenerationsPreventsRetry() -> bool {
		FakeContext       context;
		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout(5s));
		howdy::pam::PromptCoordinatorTestAccess::PrepareClaimedSubmission(
		    coordinator, std::make_unique<FakePromptSubmitter>(&context));
		howdy::pam::PromptCoordinatorTestAccess::ClosePromptGeneration(coordinator, 1);
		howdy::pam::PromptCoordinatorTestAccess::RequestShutdown(coordinator);
		const auto generation =
		    howdy::pam::PromptCoordinatorTestAccess::BeginPromptGeneration(coordinator);
		howdy::pam::PromptCoordinatorTestAccess::SubmitPromptForGenerations(coordinator);
		return Expect(generation == 0, "shutdown rejects later prompt generation") &&
		       Expect(context.prompt_submissions == 0,
		              "shutdown between generations suppresses prompt submission retry");
	}

	auto TestGenerationCloseAfterSubmissionStartsDoesNotRetry() -> bool {
		FakeContext       context{.block_submission_after_start = true};
		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout(5s));
		howdy::pam::PromptCoordinatorTestAccess::PrepareClaimedSubmission(
		    coordinator, std::make_unique<FakePromptSubmitter>(&context));
		std::jthread worker([&coordinator] -> void {
			howdy::pam::PromptCoordinatorTestAccess::SubmitPromptForGenerations(coordinator);
		});
		bool const   ok = Expect(WaitForSubmissionReady(context, 1s),
		                         "generation 1 prompt submission starts before close");
		howdy::pam::PromptCoordinatorTestAccess::ClosePromptGeneration(coordinator, 1);
		const auto generation =
		    howdy::pam::PromptCoordinatorTestAccess::BeginPromptGeneration(coordinator);
		ReleaseSubmission(context);
		worker.join();
		return ok && Expect(generation == 2, "generation 2 begins after submission starts") &&
		       Expect(context.prompt_submissions == 1, "generation close after submission starts "
		                                               "never makes second submission attempt");
	}

	auto TestMultipleGenerationRolloversSubmitOnce() -> bool {
		FakeContext       context;
		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout(5s));
		howdy::pam::PromptCoordinatorTestAccess::PrepareClaimedSubmission(
		    coordinator, std::make_unique<FakePromptSubmitter>(&context));
		howdy::pam::PromptCoordinatorTestAccess::ClosePromptGeneration(coordinator, 1);
		for (howdy::pam::SecretPromptGeneration expected = 2; expected < 5; ++expected) {
			const auto generation =
			    howdy::pam::PromptCoordinatorTestAccess::BeginPromptGeneration(coordinator);
			if (!Expect(generation == expected, "rollover generation advances monotonically")) {
				return false;
			}
			howdy::pam::PromptCoordinatorTestAccess::ClosePromptGeneration(coordinator, generation);
		}
		std::jthread worker([&coordinator] -> void {
			howdy::pam::PromptCoordinatorTestAccess::SubmitPromptForGenerations(coordinator);
		});
		const auto   final_generation =
		    howdy::pam::PromptCoordinatorTestAccess::BeginPromptGeneration(coordinator);
		const bool submission_completed = WaitForSubmissionFinished(context, 1s);
		if (!submission_completed) {
			howdy::pam::PromptCoordinatorTestAccess::RequestShutdown(coordinator);
		}
		worker.join();
		return Expect(final_generation == 5, "final rollover generation becomes active") &&
		       Expect(submission_completed, "worker wakes after multiple generation rollovers") &&
		       Expect(context.prompt_submissions == 1,
		              "multiple generation rollovers make exactly one submission attempt");
	}

	auto TestApplicationConversationStaysSerialOnCallerThread() -> bool {
		StrictConversationState conversation_state{
		    .caller_thread = std::this_thread::get_id(),
		};
		const struct pam_conv conversation{
		    .conv        = StrictConversation,
		    .appdata_ptr = &conversation_state,
		};
		pam_handle_t *pamh = nullptr;
		if (!Expect(howdy::test::PamStartForTest("howdy-thread-affinity-test", "alice",
		                                         &conversation, &pamh) == PAM_SUCCESS,
		            "thread-affinity test starts PAM transaction")) {
			return false;
		}

		FakeContext context{.use_real_auth_token = true};
		context.run_thread   = std::this_thread::get_id();
		const auto child_pid = SpawnBlockedChild();
		if (!Expect(child_pid > 0, "thread-affinity child spawned")) {
			pam_end(pamh, PAM_SYSTEM_ERR);
			return false;
		}
		context.next_child_pid = child_pid;
		PromptCoordinator coordinator(pamh, Workaround::kInput, true, false, Operations(&context),
		                              Timeout());
		const auto        result =
		    coordinator.Run(howdy::pam::testing::TestThread(), MakeCompareRequest());
		howdy::test::PamEndForTest(pamh, result.pam_status);

		return Expect(result.decision == PromptCoordinatorDecision::kPamResult,
		              "thread-affinity password wins") &&
		       Expect(result.pam_status == PAM_SUCCESS,
		              "thread-affinity real PAM token request succeeds") &&
		       Expect(conversation_state.calls == 1,
		              "thread-affinity invokes application conversation once") &&
		       Expect(!conversation_state.wrong_thread,
		              "application conversation stays on run caller thread") &&
		       Expect(!conversation_state.overlapping && !conversation_state.active,
		              "application conversation never overlaps or reenters") &&
		       Expect(context.wait_thread != context.run_thread,
		              "application conversation remains separate from compare worker") &&
		       Expect(ChildReaped(child_pid), "thread-affinity child is reaped");
	}

	auto TestBestEffortPromptSubmissionFollowsProductionSecretPromptObservation() -> bool {
		FakeContext context{
		    .use_real_auth_token         = true,
		    .block_before_conversation   = true,
		    .release_token_on_submission = true,
		};
		PromptEntryState      state{.context = &context};
		const struct pam_conv conversation{
		    .conv        = BlockingPasswordConversation,
		    .appdata_ptr = &state,
		};
		pam_handle_t *pamh = nullptr;
		if (!Expect(howdy::test::PamStartForTest("howdy-observed-prompt-test", "alice",
		                                         &conversation, &pamh) == PAM_SUCCESS,
		            "observed prompt test starts PAM transaction")) {
			return false;
		}

		const auto child_pid = SpawnChild(EXIT_SUCCESS);
		if (!Expect(child_pid > 0, "observed prompt child spawned")) {
			pam_end(pamh, PAM_SYSTEM_ERR);
			return false;
		}
		context.next_child_pid = child_pid;
		const auto ops =
		    Operations(&context, WaitForCompare, CreateProductionSecretPromptConversation);

		howdy::pam::PromptCoordinatorResult result;
		std::thread                         run_thread([&] -> void {
			context.run_thread = std::this_thread::get_id();
			PromptCoordinator coordinator(pamh, Workaround::kInput, true, false, ops, Timeout(5s));
			result = coordinator.Run(howdy::pam::testing::TestThread(), MakeCompareRequest());
		});

		bool ok = true;
		{
			std::unique_lock<std::mutex> lock(context.token_mutex);
			ok &= Expect(context.token_condition.wait_for(lock, 1s,
			                                              [&context] -> bool {
				                                              return context.before_conversation;
			                                              }),
			             "password acquisition pauses before wrapper receives secret prompt");
			ok &=
			    Expect(context.prompt_submissions == 0,
				       "face success makes no submission attempt before wrapper receives ECHO_OFF");
			context.release_conversation = true;
		}
		context.token_condition.notify_all();
		run_thread.join();
		howdy::test::PamEndForTest(pamh, result.pam_status);

		return ok &&
		       Expect(state.original_called, "original secret conversation receives prompt") &&
		       Expect(
		           state.submission_count_seen == 1,
		           "original callback may observe best-effort submission attempt already made") &&
		       Expect(context.prompt_submissions == 1,
		              "secret prompt permits exactly one submission attempt") &&
		       Expect(result.decision == PromptCoordinatorDecision::kHowdyResult,
		              "immediate face success remains Howdy result") &&
		       Expect(ChildReaped(child_pid), "observed prompt child reaped");
	}

	auto TestPasswordCallReturnedBeforeEchoOffSubmitsNoPrompt() -> bool {
		FakeContext context{
		    .use_real_auth_token           = true,
		    .block_before_conversation     = true,
		    .complete_without_conversation = true,
		};
		ObservedWrapperState  state;
		const struct pam_conv original{
		    .conv        = BatchConversation,
		    .appdata_ptr = &state,
		};
		pam_handle_t *pamh = nullptr;
		if (!Expect(howdy::test::PamStartForTest("howdy-no-secret-prompt-test", "alice", &original,
		                                         &pamh) == PAM_SUCCESS,
		            "no-secret-prompt test starts PAM transaction")) {
			return false;
		}
		const auto child_pid = SpawnChild(EXIT_SUCCESS);
		if (!Expect(child_pid > 0, "no-secret-prompt child spawned")) {
			pam_end(pamh, PAM_SYSTEM_ERR);
			return false;
		}
		context.next_child_pid = child_pid;
		const auto ops =
		    Operations(&context, WaitForCompare, CreateProductionSecretPromptConversation);
		PromptCoordinator coordinator(pamh, Workaround::kInput, true, false, ops, Timeout(5s));
		howdy::pam::PromptCoordinatorResult result;
		std::thread                         run_thread([&] -> void {
			result = coordinator.Run(howdy::pam::testing::TestThread(), MakeCompareRequest());
		});

		bool ok = true;
		{
			std::unique_lock<std::mutex> lock(context.token_mutex);
			ok &= Expect(context.token_condition.wait_for(lock, 1s,
			                                              [&context] -> bool {
				                                              return context.before_conversation;
			                                              }),
			             "no-secret-prompt password request reaches pre-conversation barrier");
		}
		ok &=
		    Expect(howdy::pam::PromptCoordinatorTestAccess::WaitForCompareSuccess(coordinator, 1s),
			       "no-secret-prompt face success publishes before password_call_returned");
		{
			std::scoped_lock const lock(context.token_mutex);
			context.release_conversation = true;
		}
		context.token_condition.notify_all();
		run_thread.join();
		howdy::test::PamEndForTest(pamh, result.pam_status);

		return ok &&
		       Expect(context.prompt_submissions == 0,
		              "password_call_returned before ECHO_OFF makes no submission attempt") &&
		       Expect(state.original_calls == 0,
		              "password_call_returned before ECHO_OFF skips application conversation") &&
		       Expect(result.decision == PromptCoordinatorDecision::kHowdyResult,
		              "face success remains winner before prompt-free password_call_returned") &&
		       Expect(ChildReaped(child_pid), "no-secret-prompt child reaped");
	}

	auto TestPromptSubmissionFailureIsHandled() -> bool {
		FakeContext       context{.fail_prompt_submission = true};
		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout());
		howdy::pam::PromptCoordinatorTestAccess::PrepareClaimedSubmission(
		    coordinator, std::make_unique<FakePromptSubmitter>(&context));
		howdy::pam::PromptCoordinatorTestAccess::SubmitPromptForGenerations(coordinator);

		return Expect(context.prompt_submissions == 1,
		              "prompt submission failure attempts submission once") &&
		       Expect(
		           howdy::pam::PromptCoordinatorTestAccess::PromptSubmissionFinished(coordinator),
		           "prompt submission exception is contained and marks completion");
	}

	auto TestProductionPromptWrapperBatchesAndFailsClosed() -> bool {
		ObservedWrapperState  state;
		const struct pam_conv original{
		    .conv        = BatchConversation,
		    .appdata_ptr = &state,
		};
		pam_handle_t *pamh = nullptr;
		if (!Expect(howdy::test::PamStartForTest("howdy-observed-wrapper-test", "alice", &original,
		                                         &pamh) == PAM_SUCCESS,
		            "observed wrapper test starts PAM transaction")) {
			return false;
		}

		auto const begin = [](void *context) -> howdy::pam::SecretPromptGeneration {
			ObserveSecretPrompt(context);
			return 1;
		};
		auto const end = [](void *, howdy::pam::SecretPromptGeneration) -> void {};
		howdy::pam::ObservedPromptConversation wrapper(
		    howdy::pam::testing::TestThread(), pamh,
		    {.context = &state, .begin = begin, .end = end});
		bool        ok = Expect(wrapper.Available(), "production observed wrapper is available") &&
		                 Expect(wrapper.Install(howdy::pam::testing::TestThread()) == PAM_SUCCESS,
		                        "production observed wrapper installs on caller thread");
		const void *item = nullptr;
		ok &= Expect(pam_get_item(pamh, PAM_CONV, &item) == PAM_SUCCESS && item != nullptr,
		             "observed wrapper test reads installed conversation");
		const auto *installed = static_cast<const struct pam_conv *>(item);
		const std::array<struct pam_message, 2> messages{
		    {
		        {.msg_style = PAM_PROMPT_ECHO_ON, .msg = "User: "},
		        {.msg_style = PAM_PROMPT_ECHO_OFF, .msg = "Password: "},
		    },
		};
		std::array<const struct pam_message *, 2> message_ptrs{
		    {&messages.front(), &messages.back()},
		};
		auto *responses = howdy::test::PamResponseSentinelForTest();
		ok &= Expect(installed->conv(2, message_ptrs.data(), &responses, installed->appdata_ptr) ==
		                 PAM_SUCCESS,
		             "observed wrapper delegates mixed prompt batch synchronously");
		ok &= Expect(state.observed_calls == 1,
		             "observed wrapper publishes one secret observation per batch");
		ok &= Expect(state.original_calls == 1,
		             "observed wrapper invokes original conversation once");
		bool response_contents_valid = false;
		if (responses != nullptr) {
			auto const response_view = std::span(responses, std::size_t{2});
			response_contents_valid  = std::string_view(response_view.front().resp) == "user" &&
			                           std::string_view(response_view.back().resp) == "secret";
			std::free(response_view.front().resp);
			std::free(response_view.back().resp);
			std::free(responses);
		}
		ok &= Expect(response_contents_valid,
		             "observed wrapper preserves original response ownership and contents");

		std::array<const struct pam_message *, 2> invalid_messages{{messages.data(), nullptr}};
		responses = howdy::test::PamResponseSentinelForTest();
		ok &= Expect(installed->conv(2, invalid_messages.data(), &responses,
		                             installed->appdata_ptr) == PAM_CONV_ERR,
		             "observed wrapper rejects invalid message batch");
		ok &= Expect(responses == nullptr, "observed wrapper clears response before validation");

		state.throw_observer = true;
		responses            = howdy::test::PamResponseSentinelForTest();
		ok &= Expect(installed->conv(2, message_ptrs.data(), &responses, installed->appdata_ptr) ==
		                 PAM_CONV_ERR,
		             "observed wrapper catches observer exception before C ABI return");
		ok &= Expect(responses == nullptr, "observer exception leaves no response");
		ok &= Expect(wrapper.RestoreOriginal(howdy::pam::testing::TestThread()) ==
		                 howdy::pam::ConversationRestoreResult::kOriginalRestored,
		             "observed wrapper restores original conversation explicitly");
		howdy::test::PamEndForTest(pamh, PAM_SUCCESS);
		return ok;
	}

	auto TestReapedChildIsNeverSignalledByCaller() -> bool {
		FakeContext context{
		    .hold_reaped_until_cancel = true,
		    .token_waits_for_reap     = true,
		};
		const auto child_pid = SpawnChild(EXIT_SUCCESS);
		if (!Expect(child_pid > 0, "reap/cancel race child spawned")) {
			return false;
		}
		context.next_child_pid = child_pid;
		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout());
		const auto        result =
		    coordinator.Run(howdy::pam::testing::TestThread(), MakeCompareRequest());
		return Expect(result.decision == PromptCoordinatorDecision::kPamResult,
		              "password_call_returned wins while reaped wait is unpublished") &&
		       Expect(context.wait_calls == 1, "reap/cancel race has one wait owner") &&
		       Expect(context.terminate_calls == 0,
		              "reap/cancel race never signals already-reaped PID") &&
		       Expect(ChildReaped(child_pid), "reap/cancel race reaps child exactly once");
	}

	auto TestStalePromptGenerationCloseIsIgnored() -> bool {
		FakeContext       context;
		PromptCoordinator coordinator(nullptr, Workaround::kInput, true, false,
		                              Operations(&context), Timeout(5s));
		howdy::pam::PromptCoordinatorTestAccess::ClosePromptGeneration(coordinator, 0);
		howdy::pam::PromptCoordinatorTestAccess::PrepareClaimedSubmission(
		    coordinator, std::make_unique<FakePromptSubmitter>(&context));
		const auto generation =
		    howdy::pam::PromptCoordinatorTestAccess::BeginPromptGeneration(coordinator);
		howdy::pam::PromptCoordinatorTestAccess::ClosePromptGeneration(coordinator, generation - 1);
		std::jthread worker([&coordinator] -> void {
			howdy::pam::PromptCoordinatorTestAccess::SubmitPromptForGenerations(coordinator);
		});
		const bool   submission_completed = WaitForSubmissionFinished(context, 1s);
		if (!submission_completed) {
			howdy::pam::PromptCoordinatorTestAccess::RequestShutdown(coordinator);
		}
		worker.join();
		return Expect(generation == 2, "stale generation test starts second generation") &&
		       Expect(submission_completed, "stale generation close preserves active generation") &&
		       Expect(context.prompt_submissions == 1,
		              "stale generation close permits one prompt submission");
	}

	auto TestCompareWaitExceptionReapsChild() -> bool {
		FakeContext context{.throw_compare_wait = true};
		const auto  child_pid = SpawnBlockedChild();
		if (!Expect(child_pid > 0, "wait-exception child spawned")) {
			return false;
		}
		context.next_child_pid = child_pid;
		PromptCoordinator coordinator(nullptr, Workaround::kOff, false, false, Operations(&context),
		                              Timeout());
		const auto        result =
		    coordinator.Run(howdy::pam::testing::TestThread(), MakeCompareRequest());
		return Expect(result.decision == PromptCoordinatorDecision::kHowdyResult,
		              "wait exception returns failed compare result") &&
		       Expect(result.compare_status ==
		                  howdy::native::EncodeWaitExitStatus(CompareExit::kAbort),
		              "wait exception maps to compare abort") &&
		       Expect(context.cleanup_calls == 1 && context.cleaned_pid == child_pid,
		              "wait exception invokes injected cleanup once") &&
		       Expect(ChildReaped(child_pid), "wait exception emergency cleanup reaps child");
	}

	// A spawn that still hands back a child with its pidfd has it reaped through that pidfd; one
	// without a pidfd is left to the spawn, which stops such a child itself.
	auto ExpectSpawnHandOff(bool throws, bool with_pidfd) -> bool {
		FakeContext       context{.throw_after_spawn = throws, .fail_after_spawn = !throws};
		const std::string label     = std::string(throws ? "throwing" : "failing") +
		                              (with_pidfd ? " spawn with pidfd" : " spawn without pidfd");
		const auto        child_pid = SpawnBlockedChild();
		if (!Expect(child_pid > 0, label + ": hand-off child spawned")) {
			return false;
		}
		context.next_child_pid = child_pid;
		bool ok                = true;
		if (with_pidfd) {
			context.next_child_pidfd = static_cast<int>(syscall(SYS_pidfd_open, child_pid, 0));
			ok &= Expect(context.next_child_pidfd >= 0, label + ": pidfd opened");
		}
		PromptCoordinator coordinator(nullptr, Workaround::kOff, false, false, Operations(&context),
		                              Timeout());
		bool              threw = false;
		try {
			const auto result =
			    coordinator.Run(howdy::pam::testing::TestThread(), MakeCompareRequest());
			ok &= Expect(result.decision == PromptCoordinatorDecision::kCompareSpawnFailed,
			             label + ": reports spawn failure");
		} catch (const std::runtime_error &) {
			threw = true;
		}
		const bool reaped = ChildReaped(child_pid);
		ok &= Expect(threw == throws, label + ": propagates the spawn outcome");
		if (with_pidfd) {
			ok &= Expect(context.cleanup_calls == 1 && reaped,
			             label + ": child is stopped and reaped through its pidfd");
		} else {
			ok &= Expect(context.cleanup_calls == 0 && !reaped,
			             label + ": child is not touched without a pidfd");
		}
		if (!reaped) {
			(void)kill(child_pid, SIGKILL);
			(void)waitpid(child_pid, nullptr, 0);
		}
		return ok;
	}

	auto TestSpawnHandOff() -> bool {
		bool ok = true;
		for (const bool throws : {true, false}) {
			for (const bool with_pidfd : {true, false}) {
				ok &= ExpectSpawnHandOff(throws, with_pidfd);
			}
		}
		return ok;
	}

	auto TestDefaultResultFailsClosed() -> bool {
		const howdy::pam::PromptCoordinatorResult result;
		return Expect(result.decision == PromptCoordinatorDecision::kPamResult,
		              "default result decision is kPamResult") &&
		       Expect(result.pam_status == PAM_SYSTEM_ERR,
		              "default result fails closed with PAM_SYSTEM_ERR");
	}
}  // namespace

auto main() -> int {
	bool ok = true;
	ok &= TestDefaultResultFailsClosed();
	ok &= TestInvalidHardTimeoutFailsClosed();
	ok &= TestCompareWinsWithoutPasswordPrompt();
	ok &= TestPamWins();
	ok &= TestPasswordCallReturnedBeforePromptSubmissionSuppressesSubmission();
	ok &= TestPromptSubmissionStartedBeforePasswordReturnAllowsOneAttempt();
	ok &= TestPromptGenerationRolloverRetriesCanceledClaim();
	ok &= TestPasswordReturnBetweenGenerationsPreventsRetry();
	ok &= TestShutdownBetweenGenerationsPreventsRetry();
	ok &= TestGenerationCloseAfterSubmissionStartsDoesNotRetry();
	ok &= TestMultipleGenerationRolloversSubmitOnce();
	ok &= TestApplicationConversationStaysSerialOnCallerThread();
	ok &= TestBestEffortPromptSubmissionFollowsProductionSecretPromptObservation();
	ok &= TestPasswordCallReturnedBeforeEchoOffSubmitsNoPrompt();
	ok &= TestPromptSubmissionFailureIsHandled();
	ok &= TestProductionPromptWrapperBatchesAndFailsClosed();
	ok &= TestReapedChildIsNeverSignalledByCaller();
	ok &= TestStalePromptGenerationCloseIsIgnored();
	ok &= TestCompareWaitExceptionReapsChild();
	ok &= TestSpawnHandOff();
	ok &= RunPromptModeTests();
	ok &= RunPromptAdapterTests();
	return ok ? 0 : 1;
}
