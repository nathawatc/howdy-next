#pragma once

#include "module/caller_thread.hpp"
#include "pam_catalog/pam_option_catalog.hpp"
#include "pam_test/prompt/prompt_coordinator_test_access.hpp"
#include "pam_test/runtime/compare_process_test_support.hpp"
#include "pam_test/support/process_test_support.hpp"
#include "prompt/observed_prompt_conversation.hpp"
#include "protocol/compare_exit.hpp"
#include "support/process_status.hpp"
#include "test_support.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>

#include <security/pam_appl.h>

namespace howdy::test::prompt_coordinator {

	using howdy::test::Expect;

	using howdy::native::CompareExit;
	using howdy::pam::CreateSecretPromptConversationFn;
	using howdy::pam::PromptCoordinator;
	using howdy::pam::PromptCoordinatorDecision;
	using howdy::pam::PromptCoordinatorOperations;
	using howdy::pam::PromptCoordinatorTimeout;
	using howdy::pam::PromptSubmitter;
	using howdy::pam::WaitForCompareProcessFn;
	using howdy::pam::Workaround;
	using namespace std::chrono_literals;

	struct FakeContext {
		std::thread::id                  run_thread;
		std::thread::id                  wait_thread;
		std::thread::id                  auth_token_thread;
		std::thread::id                  submission_thread;
		std::thread::id                  native_create_thread;
		std::thread::id                  native_install_thread;
		std::thread::id                  native_restore_thread;
		std::thread::id                  native_abort_thread;
		std::chrono::milliseconds        token_delay{0};
		PromptCoordinator               *coordinator_for_submission = nullptr;
		howdy::pam::SecretPromptObserver secret_prompt_observer{};
		std::string                      spawned_username;
		int                              spawned_config_fd = -1;
		int                              spawned_model_fd  = -1;
		std::mutex                       reap_mutex;
		std::mutex                       token_mutex;
		std::mutex                       submission_mutex;
		std::mutex                       native_prompt_mutex;
		std::condition_variable          reap_condition;
		std::condition_variable          token_condition;
		std::condition_variable          submission_condition;
		std::condition_variable          native_prompt_condition;
		std::atomic<int>                 spawn_calls{0};
		std::atomic<pid_t>               spawned_pid{-1};
		std::atomic<int>                 wait_calls{0};
		std::atomic<pid_t>               waited_pid{-1};
		std::atomic<int>                 waited_pidfd{-1};
		std::atomic<int>                 waited_verdict_fd{-1};
		std::atomic<int>                 last_wait_status{0};
		std::atomic<int>                 terminate_calls{0};
		std::atomic<pid_t>               terminated_pid{-1};
		std::atomic<int>                 cleanup_calls{0};
		std::atomic<pid_t>               cleaned_pid{-1};
		std::atomic<int>                 cleaned_pidfd{-1};
		std::atomic<int>                 preflight_calls{0};
		std::atomic<int>                 prompt_submitter_constructions{0};
		std::atomic<int>                 prompt_submissions{0};
		std::atomic<int>                 auth_token_calls{0};
		int                              token_result          = PAM_SUCCESS;
		int                              native_install_result = PAM_SUCCESS;
		std::atomic<int>                 native_abort_calls{0};
		std::atomic<int>                 native_restore_calls{0};
		std::atomic<int>                 secret_restore_calls{0};
		std::atomic<int>                 original_conversation_calls{0};
		int                              spawn_result   = 0;
		pid_t                            next_child_pid = -1;
		// Handed to the coordinator by the fake spawn, which then owns and closes it.
		int next_child_pidfd = -1;
		// Likewise handed over as the verdict socket's PAM end.
		int                                   next_verdict_fd = -1;
		std::atomic<bool>                     auth_token_active{false};
		bool                                  block_token_until_release          = false;
		bool                                  use_real_auth_token                = false;
		bool                                  block_before_conversation          = false;
		bool                                  complete_without_conversation      = false;
		bool                                  hold_reaped_until_cancel           = false;
		bool                                  token_waits_for_reap               = false;
		bool                                  token_waits_for_compare_completion = false;
		bool                                  throw_compare_wait                 = false;
		bool                                  child_reaped_by_wait               = false;
		bool                                  before_conversation                = false;
		bool                                  release_conversation               = false;
		bool                                  release_token                      = false;
		bool                                  preflight_result                   = true;
		bool                                  throw_preflight                    = false;
		bool                                  throw_preflight_unknown            = false;
		bool                                  fail_prompt_submitter_construction = false;
		bool                                  return_null_prompt_submitter       = false;
		bool                                  throw_native_prompt                = false;
		bool                                  throw_native_prompt_unknown        = false;
		bool                                  throw_secret_prompt                = false;
		bool                                  throw_secret_prompt_unknown        = false;
		bool                                  return_null_secret_prompt          = false;
		bool                                  secret_prompt_available            = true;
		int                                   secret_prompt_install_result       = PAM_SUCCESS;
		bool                                  throw_auth_token                   = false;
		bool                                  throw_auth_token_unknown           = false;
		bool                                  fail_prompt_submission             = false;
		bool                                  release_token_on_submission        = false;
		bool                                  block_submission_after_start       = false;
		std::atomic<bool>                     token_returned{false};
		std::atomic<bool>                     submission_ready{false};
		std::atomic<bool>                     submission_started_before_password_return{false};
		std::atomic<bool>                     submission_finished{false};
		bool                                  release_submission                       = false;
		bool                                  request_native_prompt                    = false;
		bool                                  complete_native_prompt                   = false;
		bool                                  native_available                         = true;
		bool                                  native_terminal_restore_failed           = false;
		bool                                  native_terminal_restore_failure_on_abort = false;
		howdy::pam::ConversationRestoreResult native_restore_result =
		    howdy::pam::ConversationRestoreResult::kOriginalRestored;
		howdy::pam::ConversationRestoreResult secret_restore_result =
		    howdy::pam::ConversationRestoreResult::kOriginalRestored;
		std::atomic<bool> native_prompt_seen{false};
		std::atomic<bool> native_prompt_installed{false};
		std::atomic<bool> native_prompt_input_sent{false};
		std::atomic<bool> native_prompt_completed{false};
		std::atomic<bool> pam_completion_observed_by_waiter{false};
		bool              suppress_secret_prompt = false;
		bool              throw_after_spawn      = false;
		bool              fail_after_spawn       = false;
	};

	class FakePromptSubmitter final : public PromptSubmitter {
	public:
		explicit FakePromptSubmitter(FakeContext *context)
		    : context_(context) {}

		void SubmitPrompt() override {
			context_->submission_thread = std::this_thread::get_id();
			const auto wait_for_release = [this] -> void {
				std::unique_lock<std::mutex> lock(context_->submission_mutex);
				context_->submission_ready = true;
				context_->submission_condition.notify_all();
				context_->submission_condition.wait(lock, [this] -> bool {
					return context_->release_submission;
				});
			};
			if (context_->coordinator_for_submission != nullptr) {
				context_->submission_started_before_password_return =
				    !howdy::pam::PromptCoordinatorTestAccess::PasswordCallReturned(
				        *context_->coordinator_for_submission);
			}
			++context_->prompt_submissions;
			if (context_->block_submission_after_start) {
				wait_for_release();
			}
			if (context_->fail_prompt_submission) {
				throw std::runtime_error("Failed to submit prompt");
			}
			if (context_->release_token_on_submission) {
				{
					std::unique_lock<std::mutex> const lock(context_->token_mutex);
					context_->release_token = true;
				}
				context_->token_condition.notify_one();
			}
			context_->submission_finished = true;
			context_->submission_condition.notify_all();
		}

	private:
		FakeContext *context_;
	};

	class FakeNativePrompt final : public NativePrompt {
	public:
		explicit FakeNativePrompt(FakeContext *context)
		    : context_(context) {}

		[[nodiscard]] auto Available() const -> bool override {
			return context_->native_available;
		}

		[[nodiscard]] auto TerminalRestoreFailed() const noexcept -> bool override {
			return context_->native_terminal_restore_failed;
		}

		auto Install([[maybe_unused]] const howdy::pam::CallerThreadToken &token) -> int override {
			context_->native_install_thread = std::this_thread::get_id();
			if (context_->native_install_result == PAM_SUCCESS) {
				context_->native_prompt_installed = true;
			}
			return context_->native_install_result;
		}

		void RequestAbort() override {
			context_->native_abort_thread = std::this_thread::get_id();
			++context_->native_abort_calls;
			context_->native_prompt_completed = true;
			context_->native_prompt_condition.notify_one();
		}

		auto RestoreOriginal([[maybe_unused]] const howdy::pam::CallerThreadToken &token) noexcept
		    -> howdy::pam::ConversationRestoreResult override {
			context_->native_restore_thread = std::this_thread::get_id();
			++context_->native_restore_calls;
			return context_->native_restore_result;
		}

	private:
		FakeContext *context_;
	};

	class FakeSecretPromptConversation final : public howdy::pam::SecretPromptConversation {
	public:
		explicit FakeSecretPromptConversation(FakeContext *context)
		    : context_(context) {}

		[[nodiscard]] auto Available() const -> bool override {
			return context_->secret_prompt_available;
		}

		auto Install([[maybe_unused]] const howdy::pam::CallerThreadToken &token) -> int override {
			return context_->secret_prompt_install_result;
		}

		auto RestoreOriginal([[maybe_unused]] const howdy::pam::CallerThreadToken &token) noexcept
		    -> howdy::pam::ConversationRestoreResult override {
			++context_->secret_restore_calls;
			return context_->secret_restore_result;
		}

	private:
		FakeContext *context_;
	};

	struct CallbackCounts {
		int spawn     = 0;
		int wait      = 0;
		int terminate = 0;
		int cleanup   = 0;
		int preflight = 0;
		int submitter = 0;
		int auth      = 0;
	};

	[[nodiscard]] inline auto SameCallbackCounts(const CallbackCounts &lhs,
	                                             const CallbackCounts &rhs) -> bool {
		return lhs.spawn == rhs.spawn && lhs.wait == rhs.wait && lhs.terminate == rhs.terminate &&
		       lhs.cleanup == rhs.cleanup && lhs.preflight == rhs.preflight &&
		       lhs.submitter == rhs.submitter && lhs.auth == rhs.auth;
	}

	inline auto SpawnCompareProcess(void *context, const howdy::pam::CompareLaunchRequest &request,
	                                howdy::pam::SpawnedCompareProcess *process) -> int {
		auto &fake = *static_cast<FakeContext *>(context);
		*process   = {};

		++fake.spawn_calls;
		fake.spawned_username  = std::string(request.username);
		fake.spawned_config_fd = request.config_fd;
		fake.spawned_model_fd  = request.model_fd;

		if (fake.spawn_result != 0) {
			return fake.spawn_result;
		}

		process->child = howdy::pam::runtime::TrackedChild(
		    fake.next_child_pid, howdy::native::ScopedFd(std::exchange(fake.next_child_pidfd, -1)));
		process->verdict_fd.Reset(std::exchange(fake.next_verdict_fd, -1));
		fake.spawned_pid = process->child.Pid();
		if (fake.throw_after_spawn) {
			throw std::runtime_error("Fake compare spawn failure after hand-off");
		}
		return fake.fail_after_spawn ? EIO : 0;
	}

	inline auto WaitForNativePromptCompletion(FakeContext &fake) -> bool {
		std::unique_lock<std::mutex> lock(fake.native_prompt_mutex);
		if (!fake.native_prompt_condition.wait_for(lock, 2s, [&fake] -> bool {
			    return fake.native_prompt_seen.load();
		    })) {
			return false;
		}
		if (fake.complete_native_prompt &&
		    !fake.native_prompt_condition.wait_for(lock, 2s, [&fake] -> bool {
			    return fake.native_prompt_completed.load();
		    })) {
			return false;
		}
		if (fake.complete_native_prompt) {
			fake.pam_completion_observed_by_waiter = true;
		}
		return true;
	}

	inline void CancelAndReapCompare(void                              *context,
	                                 howdy::pam::runtime::TrackedChild &child) noexcept;

	inline auto WaitForCompare(void *context, howdy::pam::SpawnedCompareProcess &process,
	                           [[maybe_unused]] std::chrono::steady_clock::time_point deadline,
	                           void                                      *cancellation_context,
	                           howdy::pam::CompareCancellationRequestedFn cancellation_requested,
	                           int                                        cancellation_fd) -> int {
		(void)cancellation_fd;
		auto       &fake      = *static_cast<FakeContext *>(context);
		const pid_t child_pid = process.child.Pid();
		++fake.wait_calls;
		fake.waited_pid        = child_pid;
		fake.waited_pidfd      = process.child.Pidfd();
		fake.waited_verdict_fd = process.verdict_fd.Get();
		fake.wait_thread       = std::this_thread::get_id();
		if (fake.throw_compare_wait) {
			throw std::runtime_error("simulated compare wait failure");
		}
		if (fake.request_native_prompt && !WaitForNativePromptCompletion(fake)) {
			CancelAndReapCompare(context, process.child);
			return howdy::native::EncodeWaitExitStatus(CompareExit::kAbort);
		}
		while (true) {
			int         status = 0;
			const pid_t result = waitpid(child_pid, &status, WNOHANG);
			if (result == child_pid) {
				fake.last_wait_status = status;
				{
					std::scoped_lock const lock(fake.reap_mutex);
					fake.child_reaped_by_wait = true;
				}
				fake.reap_condition.notify_one();
				while (fake.hold_reaped_until_cancel && cancellation_requested != nullptr &&
				       !cancellation_requested(cancellation_context)) {
					std::this_thread::yield();
				}
				return status;
			}
			if (result < 0 && errno == EINTR) {
				continue;
			}
			if (result == 0 && cancellation_requested != nullptr &&
			    cancellation_requested(cancellation_context)) {
				++fake.terminate_calls;
				fake.terminated_pid = child_pid;
				(void)kill(child_pid, SIGTERM);
				if (!howdy::test::process::ReapTestChild(child_pid, &status)) {
					return howdy::native::EncodeWaitExitStatus(CompareExit::kAbort);
				}
				fake.last_wait_status = status;
				return status;
			}
			if (result == 0) {
				std::this_thread::sleep_for(1ms);
				continue;
			}
			return howdy::native::EncodeWaitExitStatus(CompareExit::kAbort);
		}
	}

	inline void CancelAndReapCompare(void                              *context,
	                                 howdy::pam::runtime::TrackedChild &child) noexcept {
		auto       &fake      = *static_cast<FakeContext *>(context);
		const pid_t child_pid = child.Pid();
		++fake.cleanup_calls;
		fake.cleaned_pid   = child_pid;
		fake.cleaned_pidfd = child.Pidfd();
		(void)kill(child_pid, SIGTERM);
		int status = 0;
		(void)howdy::test::process::ReapTestChild(child_pid, &status);
		fake.last_wait_status = status;
	}

	inline auto InputPreflight(void *context) -> bool {
		auto &fake = *static_cast<FakeContext *>(context);
		++fake.preflight_calls;
		if (fake.throw_preflight) {
			throw std::runtime_error("Simulated input preflight failure");
		}
		if (fake.throw_preflight_unknown) {
			howdy::test::ThrowNonStandardExceptionForTest();
		}
		return fake.preflight_result;
	}

	inline auto CreatePromptSubmitter(void *context) -> std::unique_ptr<PromptSubmitter> {
		auto &fake = *static_cast<FakeContext *>(context);
		++fake.prompt_submitter_constructions;
		if (fake.fail_prompt_submitter_construction) {
			throw std::runtime_error("Failed to create prompt submitter");
		}
		if (fake.return_null_prompt_submitter) {
			return nullptr;
		}
		return std::make_unique<FakePromptSubmitter>(&fake);
	}

	inline auto CreateNativePrompt(void                                                 *context,
	                               [[maybe_unused]] const howdy::pam::CallerThreadToken &token,
	                               pam_handle_t *pamh) -> std::unique_ptr<NativePrompt> {
		(void)pamh;
		auto &fake                = *static_cast<FakeContext *>(context);
		fake.native_create_thread = std::this_thread::get_id();
		if (fake.throw_native_prompt) {
			throw std::runtime_error("Failed to create native prompt");
		}
		if (fake.throw_native_prompt_unknown) {
			howdy::test::ThrowNonStandardExceptionForTest();
		}
		return std::make_unique<FakeNativePrompt>(&fake);
	}

	inline auto
	CreateSecretPromptConversation(void                                                 *context,
	                               [[maybe_unused]] const howdy::pam::CallerThreadToken &token,
	                               pam_handle_t *pamh, howdy::pam::SecretPromptObserver observer)
	    -> std::unique_ptr<howdy::pam::SecretPromptConversation> {
		(void)pamh;
		auto &fake                  = *static_cast<FakeContext *>(context);
		fake.secret_prompt_observer = observer;
		if (fake.throw_secret_prompt) {
			throw std::runtime_error("Failed to create secret prompt observer");
		}
		if (fake.throw_secret_prompt_unknown) {
			howdy::test::ThrowNonStandardExceptionForTest();
		}
		if (fake.return_null_secret_prompt) {
			return nullptr;
		}
		return std::make_unique<FakeSecretPromptConversation>(&fake);
	}

	inline auto RequestTokenUntilRelease(FakeContext &fake) -> int {
		std::unique_lock<std::mutex> lock(fake.token_mutex);
		fake.before_conversation = true;
		fake.token_condition.notify_all();
		if (!fake.token_condition.wait_for(lock, 2s, [&fake] -> bool {
			    return fake.release_token;
		    })) {
			fake.auth_token_active = false;
			return PAM_SYSTEM_ERR;
		}
		fake.auth_token_active = false;
		fake.token_returned    = true;
		fake.token_condition.notify_all();
		return fake.token_result;
	}

	inline auto RequestRealAuthToken(FakeContext &fake, pam_handle_t *pamh) -> int {
		if (fake.block_before_conversation) {
			std::unique_lock<std::mutex> lock(fake.token_mutex);
			fake.before_conversation = true;
			fake.token_condition.notify_all();
			if (!fake.token_condition.wait_for(lock, 2s, [&fake] -> bool {
				    return fake.release_conversation;
			    })) {
				fake.auth_token_active = false;
				return PAM_SYSTEM_ERR;
			}
		}
		if (fake.complete_without_conversation) {
			fake.auth_token_active = false;
			return fake.token_result;
		}
		const void *item   = nullptr;
		int         result = pam_get_item(pamh, PAM_CONV, &item);
		if (result == PAM_SUCCESS && item != nullptr) {
			const auto              *conversation = static_cast<const struct pam_conv *>(item);
			const struct pam_message message{
			    .msg_style = PAM_PROMPT_ECHO_OFF,
			    .msg       = "Password: ",
			};
			const struct pam_message *message_ptr = &message;
			struct pam_response      *response    = nullptr;
			result = conversation->conv(1, &message_ptr, &response, conversation->appdata_ptr);
			if (response != nullptr) {
				std::free(response->resp);
				std::free(response);
			}
		}
		fake.auth_token_active = false;
		return result;
	}

	inline auto RequestAuthToken(void                                                 *context,
	                             [[maybe_unused]] const howdy::pam::CallerThreadToken &token,
	                             pam_handle_t *pamh) -> int {
		auto &fake = *static_cast<FakeContext *>(context);
		++fake.auth_token_calls;
		fake.auth_token_thread = std::this_thread::get_id();
		fake.auth_token_active = true;
		if (fake.throw_auth_token) {
			throw std::runtime_error("Failed to request auth token");
		}
		if (fake.throw_auth_token_unknown) {
			howdy::test::ThrowNonStandardExceptionForTest();
		}
		const auto generation =
		    !fake.suppress_secret_prompt && !fake.use_real_auth_token &&
		            fake.secret_prompt_observer.begin != nullptr
		        ? fake.secret_prompt_observer.begin(fake.secret_prompt_observer.context)
		        : 0;

		class GenerationScope {
		public:
			GenerationScope(howdy::pam::SecretPromptObserver   observer,
			                howdy::pam::SecretPromptGeneration generation)
			    : observer_(observer)
			    , generation_(generation) {}

			GenerationScope(const GenerationScope &)                     = delete;
			auto operator=(const GenerationScope &) -> GenerationScope & = delete;
			GenerationScope(GenerationScope &&)                          = delete;
			auto operator=(GenerationScope &&) -> GenerationScope &      = delete;

			~GenerationScope() {
				if (generation_ != 0) {
					observer_.end(observer_.context, generation_);
				}
			}

		private:
			howdy::pam::SecretPromptObserver   observer_{};
			howdy::pam::SecretPromptGeneration generation_ = 0;
		};

		const GenerationScope generation_scope{fake.secret_prompt_observer, generation};

		if (fake.block_token_until_release) {
			return RequestTokenUntilRelease(fake);
		}
		if (fake.use_real_auth_token) {
			return RequestRealAuthToken(fake, pamh);
		}
		if (fake.token_waits_for_reap) {
			std::unique_lock<std::mutex> lock(fake.reap_mutex);
			fake.reap_condition.wait_for(lock, 1s, [&fake] -> bool {
				return fake.child_reaped_by_wait;
			});
		}
		// The reap signal fires before the coordinator publishes the compare result, so a
		// password return right after it can win the first-completion race. Wait for the
		// published result. The observer context is the coordinator; it is only populated when
		// the input workaround creates the secret prompt conversation.
		if (fake.token_waits_for_compare_completion &&
		    fake.secret_prompt_observer.context != nullptr) {
			(void)howdy::pam::PromptCoordinatorTestAccess::WaitForCompareCompletion(
			    *static_cast<PromptCoordinator *>(fake.secret_prompt_observer.context), 1s);
		}
		if (fake.request_native_prompt) {
			(void)pamh;
			fake.native_prompt_seen = true;
			fake.native_prompt_condition.notify_all();
			if (fake.complete_native_prompt) {
				fake.native_prompt_input_sent = true;
				fake.native_prompt_completed  = true;
				fake.native_prompt_condition.notify_one();
			} else {
				std::unique_lock<std::mutex> lock(fake.native_prompt_mutex);
				if (!fake.native_prompt_condition.wait_for(lock, 2s, [&fake] -> bool {
					    return fake.native_prompt_completed.load();
				    })) {
					fake.auth_token_active = false;
					return PAM_SYSTEM_ERR;
				}
			}
			if (fake.native_terminal_restore_failure_on_abort) {
				fake.native_terminal_restore_failed = true;
			}
			fake.auth_token_active = false;
			return fake.token_result;
		}
		std::this_thread::sleep_for(fake.token_delay);
		fake.auth_token_active = false;
		return fake.token_result;
	}

	inline auto
	Operations(FakeContext *context, WaitForCompareProcessFn wait_fn = WaitForCompare,
	           CreateSecretPromptConversationFn secret_fn = CreateSecretPromptConversation)
	    -> PromptCoordinatorOperations {
		auto operations = PromptCoordinatorOperations::Create(
		    context, SpawnCompareProcess, wait_fn, CancelAndReapCompare, InputPreflight,
		    CreatePromptSubmitter, CreateNativePrompt, secret_fn, RequestAuthToken);
		if (!operations.has_value()) {
			std::abort();
		}
		return *operations;
	}

	inline auto Timeout(std::chrono::steady_clock::duration duration = 5s)
	    -> PromptCoordinatorTimeout {
		auto timeout = PromptCoordinatorTimeout::Create(duration);
		if (!timeout.has_value()) {
			std::abort();
		}
		return *timeout;
	}

	inline auto WaitForSubmissionReady(FakeContext                        &context,
	                                   std::chrono::steady_clock::duration timeout) -> bool {
		std::unique_lock<std::mutex> lock(context.submission_mutex);
		return context.submission_condition.wait_for(lock, timeout, [&context] -> bool {
			return context.submission_ready.load();
		});
	}

	inline auto WaitForSubmissionFinished(FakeContext                        &context,
	                                      std::chrono::steady_clock::duration timeout) -> bool {
		std::unique_lock<std::mutex> lock(context.submission_mutex);
		return context.submission_condition.wait_for(lock, timeout, [&context] -> bool {
			return context.submission_finished.load();
		});
	}

	inline void ReleaseSubmission(FakeContext &context) {
		{
			std::scoped_lock const lock(context.submission_mutex);
			context.release_submission = true;
		}
		context.submission_condition.notify_all();
	}

	inline auto GetCallbackCounts(const FakeContext &context) -> CallbackCounts {
		return CallbackCounts{
		    .spawn     = context.spawn_calls.load(),
		    .wait      = context.wait_calls.load(),
		    .terminate = context.terminate_calls.load(),
		    .cleanup   = context.cleanup_calls.load(),
		    .preflight = context.preflight_calls.load(),
		    .submitter = context.prompt_submitter_constructions.load(),
		    .auth      = context.auth_token_calls.load(),
		};
	}

	// The fake spawn never touches the descriptors, so any numbers do; tests that run the
	// production spawn pass real ones.
	inline auto MakeCompareRequest(std::string_view username = "alice", int config_fd = 40,
	                               int model_fd = 41) -> howdy::pam::CompareLaunchRequest {
		return {
		    .username  = std::string(username),
		    .config_fd = config_fd,
		    .model_fd  = model_fd,
		};
	}
}  // namespace howdy::test::prompt_coordinator
