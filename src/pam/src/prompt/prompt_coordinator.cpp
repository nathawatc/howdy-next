#ifndef _GNU_SOURCE
#	define _GNU_SOURCE
#endif

#include "prompt/prompt_coordinator.hpp"

#include "base/error_message.hpp"
#include "module/caller_thread.hpp"
#include "pam_catalog/pam_option_catalog.hpp"
#include "prompt/conversation_restore.hpp"
#include "prompt/internal_fd.hpp"
#include "prompt/observed_prompt_conversation.hpp"
#include "prompt/prompt_submitter.hpp"
#include "prompt/workaround.hpp"
#include "protocol/compare_exit.hpp"
#include "runtime/compare_launch.hpp"
#include "support/eintr.hpp"
#include "support/process_status.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <limits>
#include <mutex>
#include <thread>

#include <stdlib.h>
#include <string.h>

#include <sys/eventfd.h>
#include <sys/syslog.h>
#include <sys/types.h>

namespace {

	constexpr auto kPromptCompletionGrace = std::chrono::milliseconds(100);

	auto SystemErrorResult() -> howdy::pam::PromptCoordinatorResult {
		return {
		    .decision   = howdy::pam::PromptCoordinatorDecision::kPamResult,
		    .pam_status = PAM_SYSTEM_ERR,
		};
	}

}  // namespace

namespace howdy::pam {

	PromptCoordinator::PromptCoordinator(pam_handle_t *pamh, Workaround workaround,
	                                     bool ask_auth_tok, bool existing_auth_token,
	                                     PromptCoordinatorOperations operations,
	                                     PromptCoordinatorTimeout    hard_timeout)
	    : pamh_(pamh)
	    , requested_workaround_(workaround)
	    , ask_auth_tok_(ask_auth_tok)
	    , existing_auth_token_(existing_auth_token)
	    , hard_timeout_(hard_timeout.Duration())
	    , operations_(operations)
	    , effective_workaround_(workaround) {}

	void PromptCoordinator::SignalCancellation(const CallerThreadToken &token) noexcept {
		const eventfd_t value = 1;
		if (howdy::native::RetryOnEintr([&] -> int {
			    return eventfd_write(cancellation_fd_.Get(), value);
		    }) != 0 &&
		    errno != EAGAIN) {
			const int error_number = errno;
			{
				std::scoped_lock const lock(mutex_);
				state_.cancellation_signal_failed = true;
			}
			std::array<char, 128> error_buffer{};
			const char           *error_text =
			    strerror_r(error_number, error_buffer.data(), error_buffer.size());
			PamLog(token, pamh_, LOG_ERR, "Compare cancellation eventfd write failed: {} ({})",
			       error_text != nullptr ? error_text : "unknown error", error_number);
		}
	}

	auto PromptCoordinator::CancellationRequested(void *context) -> bool {
		auto                  &coordinator = *static_cast<PromptCoordinator *>(context);
		std::scoped_lock const lock(coordinator.mutex_);
		return coordinator.state_.cancellation_requested;
	}

	auto PromptCoordinator::SecretPromptBegin(void *context) noexcept -> SecretPromptGeneration {
		auto                  &coordinator = *static_cast<PromptCoordinator *>(context);
		SecretPromptGeneration generation  = 0;
		{
			std::scoped_lock const lock(coordinator.mutex_);
			if (coordinator.state_.password_call_entered &&
			    !coordinator.state_.password_call_returned &&
			    !coordinator.state_.shutdown_requested) {
				if (coordinator.state_.submission == PromptSubmissionState::kClaimed) {
					coordinator.state_.submission         = PromptSubmissionState::kPending;
					coordinator.state_.claimed_generation = 0;
				}
				generation = coordinator.state_.secret_prompt_generation ==
				                     std::numeric_limits<SecretPromptGeneration>::max()
				                 ? 1
				                 : coordinator.state_.secret_prompt_generation + 1;
				coordinator.state_.secret_prompt_generation = generation;
				coordinator.state_.secret_prompt_active     = true;
			}
		}
		coordinator.condition_.notify_all();
		return generation;
	}

	void PromptCoordinator::SecretPromptEnd(void                  *context,
	                                        SecretPromptGeneration generation) noexcept {
		auto &coordinator = *static_cast<PromptCoordinator *>(context);
		{
			std::scoped_lock const lock(coordinator.mutex_);
			if (generation == 0 || generation != coordinator.state_.secret_prompt_generation) {
				return;
			}
			coordinator.state_.secret_prompt_active = false;
			if (coordinator.state_.submission == PromptSubmissionState::kClaimed &&
			    coordinator.state_.claimed_generation == generation) {
				coordinator.state_.submission         = PromptSubmissionState::kPending;
				coordinator.state_.claimed_generation = 0;
			}
		}
		coordinator.condition_.notify_all();
	}

	auto PromptCoordinator::WaitForCompare(
	    pid_t child_pid, std::chrono::steady_clock::time_point compare_deadline) noexcept -> int {
		int status = howdy::native::EncodeWaitExitStatus(howdy::native::CompareExit::kAbort);
		try {
			status = operations_.WaitForCompareProcess(
			    child_pid, child_pidfd_.Get(), compare_verdict_fd_.Get(), compare_deadline, this,
			    CancellationRequested, cancellation_fd_.Get());
		} catch (const std::exception &error) {
			syslog(LOG_AUTHPRIV | LOG_ERR, "pam_howdy: Compare wait failed: %s", error.what());
			operations_.CancelAndReapCompareProcess(child_pid, child_pidfd_.Get());
		} catch (...) {
			syslog(LOG_AUTHPRIV | LOG_ERR,
			       "pam_howdy: Compare wait failed with non-standard exception");
			operations_.CancelAndReapCompareProcess(child_pid, child_pidfd_.Get());
		}
		return status;
	}

	auto PromptCoordinator::PublishCompareCompletion(int status) -> SuccessAction {
		std::unique_lock<std::mutex> lock(mutex_);
		state_.compare_status    = status;
		state_.compare_succeeded = WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS;
		if (state_.first_completion == FirstCompletion::kNone) {
			state_.first_completion = FirstCompletion::kCompare;
		}
		condition_.notify_all();
		if (state_.first_completion != FirstCompletion::kCompare || !state_.compare_succeeded ||
		    state_.password_call_returned || state_.shutdown_requested) {
			return SuccessAction::kNone;
		}
		if (effective_workaround_ == Workaround::kNative && native_prompt_ != nullptr) {
			return SuccessAction::kAbortNative;
		}
		if (effective_workaround_ != Workaround::kInput ||
		    state_.submission != PromptSubmissionState::kPending) {
			return SuccessAction::kNone;
		}

		condition_.wait(lock, [this] -> bool {
			return state_.secret_prompt_active || state_.password_call_returned ||
			       state_.shutdown_requested;
		});
		if (!state_.secret_prompt_active || state_.password_call_returned ||
		    state_.submission != PromptSubmissionState::kPending || state_.shutdown_requested) {
			return SuccessAction::kNone;
		}
		state_.submission         = PromptSubmissionState::kClaimed;
		state_.claimed_generation = state_.secret_prompt_generation;
		return SuccessAction::kSubmitPrompt;
	}

	void PromptCoordinator::RequestNativeAbort() noexcept {
		try {
			native_prompt_->RequestAbort();
		} catch (const std::exception &error) {
			syslog(LOG_AUTHPRIV | LOG_WARNING, "pam_howdy: Native prompt abort failed: %s",
			       error.what());
		} catch (...) {
			syslog(LOG_AUTHPRIV | LOG_WARNING,
			       "pam_howdy: Native prompt abort failed with non-standard exception");
		}
	}

	auto PromptCoordinator::WaitForPromptSubmissionClaim() -> bool {
		std::unique_lock<std::mutex> lock(mutex_);
		condition_.wait(lock, [this] -> bool {
			return state_.password_call_returned || state_.shutdown_requested ||
			       state_.first_completion != FirstCompletion::kCompare ||
			       !state_.compare_succeeded ||
			       state_.submission == PromptSubmissionState::kSubmitting ||
			       state_.submission == PromptSubmissionState::kFinished ||
			       (state_.submission == PromptSubmissionState::kPending &&
			        state_.secret_prompt_active);
		});
		if (state_.password_call_returned || state_.shutdown_requested ||
		    state_.first_completion != FirstCompletion::kCompare || !state_.compare_succeeded ||
		    state_.submission != PromptSubmissionState::kPending || !state_.secret_prompt_active) {
			return false;
		}
		state_.submission         = PromptSubmissionState::kClaimed;
		state_.claimed_generation = state_.secret_prompt_generation;
		return true;
	}

	auto PromptCoordinator::SubmitPromptAndRecordResult() noexcept -> PromptSubmissionResult {
		{
			std::scoped_lock const lock(mutex_);
			if (state_.first_completion != FirstCompletion::kCompare || !state_.compare_succeeded ||
			    !state_.secret_prompt_active || state_.password_call_returned ||
			    state_.submission != PromptSubmissionState::kClaimed ||
			    state_.claimed_generation != state_.secret_prompt_generation ||
			    state_.shutdown_requested) {
				if (state_.submission == PromptSubmissionState::kClaimed) {
					state_.submission         = PromptSubmissionState::kPending;
					state_.claimed_generation = 0;
				}
				const bool retry = state_.first_completion == FirstCompletion::kCompare &&
				                   state_.compare_succeeded && !state_.password_call_returned &&
				                   !state_.shutdown_requested &&
				                   state_.submission == PromptSubmissionState::kPending;
				return retry ? PromptSubmissionResult::kRetry : PromptSubmissionResult::kStop;
			}
			// This Claimed -> Submitting transition linearizes prompt submission against password
			// return. Whichever transition acquires mutex_ first wins; no external I/O holds
			// mutex_.
			state_.submission = PromptSubmissionState::kSubmitting;
		}

		bool submission_failed = false;
		try {
			if (prompt_submitter_ == nullptr) {
				submission_failed = true;
			} else {
				prompt_submitter_->SubmitPrompt();
			}
		} catch (const std::exception &error) {
			syslog(LOG_AUTHPRIV | LOG_WARNING, "pam_howdy: Input prompt submission failed: %s",
			       error.what());
			submission_failed = true;
		} catch (...) {
			syslog(LOG_AUTHPRIV | LOG_WARNING,
			       "pam_howdy: Input prompt submission failed with non-standard exception");
			submission_failed = true;
		}
		std::unique_lock<std::mutex> lock(mutex_);
		state_.submission = PromptSubmissionState::kFinished;
		if (!submission_failed) {
			condition_.wait_for(lock, kPromptCompletionGrace, [this] -> bool {
				return state_.password_call_returned || state_.shutdown_requested;
			});
		}
		const bool prompt_failed = submission_failed || !state_.password_call_returned;
		lock.unlock();
		if (prompt_failed) {
			syslog(
			    LOG_AUTHPRIV | LOG_ERR,
			    "pam_howdy: Input prompt workaround cancellation failed; waiting for user/password "
			    "prompt to complete");
		}
		return PromptSubmissionResult::kStop;
	}

	void PromptCoordinator::SubmitPromptForGenerations() noexcept {
		while (true) {
			const auto result = SubmitPromptAndRecordResult();
			if (result != PromptSubmissionResult::kRetry || !WaitForPromptSubmissionClaim()) {
				return;
			}
		}
	}

	void PromptCoordinator::CompareWorker(
	    pid_t child_pid, std::chrono::steady_clock::time_point compare_deadline) noexcept {
		const int           status = WaitForCompare(child_pid, compare_deadline);
		const SuccessAction action = PublishCompareCompletion(status);
		if (action == SuccessAction::kAbortNative) {
			RequestNativeAbort();
		} else if (action == SuccessAction::kSubmitPrompt) {
			SubmitPromptForGenerations();
		}
	}

	void PromptCoordinator::DisableNativeWorkaround(const CallerThreadToken &token,
	                                                bool                     unavailable) {
		const bool fallback_to_input = requested_workaround_ == Workaround::kNativeInput;
		if (unavailable) {
			PamLog(token, pamh_, LOG_INFO,
			       fallback_to_input
			           ? "Native prompt conversation unavailable, falling back to input workaround"
					   : "Native prompt conversation unavailable, disabling prompt workaround");
		}
		effective_workaround_ = fallback_to_input ? Workaround::kInput : Workaround::kOff;
		native_prompt_.reset();
	}

	void PromptCoordinator::ConfigureNativeWorkaround(const CallerThreadToken &token) {
		try {
			native_prompt_ = operations_.CreateNativePrompt(token, pamh_);
		} catch (const std::exception &error) {
			PamLog(token, pamh_, LOG_WARNING, "Native prompt conversation setup failed: {}",
			       error.what());
		} catch (...) {
			PamLog(token, pamh_, LOG_WARNING,
			       "Native prompt conversation setup failed with non-standard exception");
		}

		if (native_prompt_ == nullptr || !native_prompt_->Available()) {
			DisableNativeWorkaround(token, true);
			return;
		}

		const int install_result = native_prompt_->Install(token);
		if (install_result == PAM_SUCCESS) {
			effective_workaround_ = Workaround::kNative;
			return;
		}
		PamLog(token, pamh_, LOG_WARNING, "Failed to install native prompt conversation: {}",
		       install_result);
		DisableNativeWorkaround(token, false);
	}

	auto PromptCoordinator::ConfigurePromptWorkaround(const CallerThreadToken &token) -> bool {
		const bool wants_native_prompt = requested_workaround_ == Workaround::kNative ||
		                                 requested_workaround_ == Workaround::kNativeInput;
		if (wants_native_prompt && ask_auth_tok_ && !existing_auth_token_) {
			ConfigureNativeWorkaround(token);
		}

		ConfigureInputWorkaround(token);
		return effective_workaround_ == Workaround::kNative
		           ? native_prompt_ != nullptr && !existing_auth_token_
				   : ShouldAskForPassword(ask_auth_tok_, effective_workaround_,
				                          existing_auth_token_);
	}

	void PromptCoordinator::ConfigureInputWorkaround(const CallerThreadToken &token) {
		if (effective_workaround_ != Workaround::kInput || !ask_auth_tok_ || existing_auth_token_) {
			return;
		}

		if (!operations_.InputPromptPreflight()) {
			PamLog(token, pamh_, LOG_WARNING,
			       "Input prompt workaround preflight failed; falling back to "
			       "standard PAM prompt");
			effective_workaround_ = Workaround::kOff;
			return;
		}

		try {
			prompt_submitter_ = operations_.CreatePromptSubmitter();
			if (prompt_submitter_ == nullptr) {
				PamLog(token, pamh_, LOG_ERR,
				       "Input prompt workaround setup failed: submission backend unavailable");
				effective_workaround_ = Workaround::kOff;
			}
		} catch (const std::exception &err) {
			PamLog(token, pamh_, LOG_ERR, "Input prompt workaround setup failed: {}", err.what());
			effective_workaround_ = Workaround::kOff;
		} catch (...) {
			PamLog(token, pamh_, LOG_ERR,
			       "Input prompt workaround setup failed with non-standard exception");
			effective_workaround_ = Workaround::kOff;
		}
		if (effective_workaround_ != Workaround::kInput) {
			return;
		}

		// An observation setup failure tears down what was built and leaves the standard prompt.
		const auto disable_input_workaround = [this] -> void {
			secret_prompt_conversation_.reset();
			prompt_submitter_.reset();
			effective_workaround_ = Workaround::kOff;
		};

		try {
			secret_prompt_conversation_ = operations_.CreateSecretPromptConversation(
			    token, pamh_,
			    {.context = this, .begin = SecretPromptBegin, .end = SecretPromptEnd});
			if (secret_prompt_conversation_ == nullptr ||
			    !secret_prompt_conversation_->Available() ||
			    secret_prompt_conversation_->Install(token) != PAM_SUCCESS) {
				PamLog(token, pamh_, LOG_ERR, "Input prompt observation setup failed");
				disable_input_workaround();
			}
		} catch (const std::exception &error) {
			PamLog(token, pamh_, LOG_ERR, "Input prompt observation setup failed: {}",
			       error.what());
			disable_input_workaround();
		} catch (...) {
			PamLog(token, pamh_, LOG_ERR,
			       "Input prompt observation setup failed with non-standard exception");
			disable_input_workaround();
		}
	}

	auto PromptCoordinator::RestorePromptConversation(const CallerThreadToken &token) noexcept
	    -> ConversationRestoreResult {
		auto result = ConversationRestoreResult::kOriginalRestored;
		if (secret_prompt_conversation_ != nullptr) {
			result = secret_prompt_conversation_->RestoreOriginal(token);
		} else if (native_prompt_ != nullptr) {
			result = native_prompt_->RestoreOriginal(token);
		}
		if (result == ConversationRestoreResult::kOriginalRestored) {
			return result;
		}
		PamLog(token, pamh_, LOG_CRIT,
		       result == ConversationRestoreResult::kFailClosedInstalled
		           ? "PAM conversation restoration failed; fail-closed callback installed"
				   : "PAM conversation restoration unsafe; callback context quarantined");
		return result;
	}

	void PromptCoordinator::InitializeRunState(bool ask_pass) {
		std::scoped_lock const lock(mutex_);
		if (!ask_pass) {
			return;
		}
		state_.submission = effective_workaround_ == Workaround::kInput
		                        ? PromptSubmissionState::kPending
		                        : PromptSubmissionState::kNotApplicable;
	}

	void PromptCoordinator::PublishPasswordCallEntered() {
		std::scoped_lock const lock(mutex_);
		state_.password_call_entered = true;
	}

	void PromptCoordinator::CleanupSpawnedChild(
	    const CallerThreadToken &token, pid_t child_pid,
	    std::chrono::steady_clock::time_point compare_deadline) noexcept {
		{
			std::scoped_lock const lock(mutex_);
			state_.cancellation_requested = true;
			state_.shutdown_requested     = true;
		}
		SignalCancellation(token);
		condition_.notify_all();
		CompareWorker(child_pid, compare_deadline);
		child_pidfd_.Reset();
		compare_verdict_fd_.Reset();
		(void)RestorePromptConversation(token);
	}

	auto PromptCoordinator::RequestPassword(const CallerThreadToken &token) noexcept -> int {
		try {
			return operations_.RequestAuthToken(token, pamh_);
		} catch (const std::exception &error) {
			PamLog(token, pamh_, LOG_ERR, "Password request failed: {}", error.what());
		} catch (...) {
			PamLog(token, pamh_, LOG_ERR, "Password request failed with non-standard exception");
		}
		return PAM_SYSTEM_ERR;
	}

	void PromptCoordinator::PublishPasswordCallReturned(const CallerThreadToken &token) {
		bool should_signal = false;
		{
			std::scoped_lock const lock(mutex_);
			state_.password_call_returned = true;
			state_.secret_prompt_active   = false;
			if (state_.submission == PromptSubmissionState::kClaimed) {
				state_.submission         = PromptSubmissionState::kPending;
				state_.claimed_generation = 0;
			}
			if (state_.first_completion == FirstCompletion::kNone) {
				state_.first_completion       = FirstCompletion::kPassword;
				state_.cancellation_requested = true;
				should_signal                 = true;
			}
		}
		if (should_signal) {
			SignalCancellation(token);
		}
		condition_.notify_all();
	}

	auto PromptCoordinator::BuildResult(bool ask_pass, int pam_result) -> PromptCoordinatorResult {
		std::scoped_lock const  lock(mutex_);
		PromptCoordinatorResult result{
		    .compare_status = state_.compare_status,
		    .pam_status     = pam_result,
		};
		if (state_.first_completion == FirstCompletion::kPassword) {
			result.decision = PromptCoordinatorDecision::kPamResult;
		} else if (!state_.compare_succeeded && ask_pass) {
			result.decision = PromptCoordinatorDecision::kPasswordFallback;
		} else {
			result.decision = PromptCoordinatorDecision::kHowdyResult;
		}
		return result;
	}

	auto PromptCoordinator::Run(const CallerThreadToken &token, const CompareLaunchRequest &request)
	    -> PromptCoordinatorResult {
		if (!token.Check()) {
			return SystemErrorResult();
		}
		if (run_started_) {
			return {.decision = PromptCoordinatorDecision::kAlreadyRun};
		}
		run_started_     = true;
		cancellation_fd_ = detail::NormalizeInternalFd(
		    howdy::native::ScopedFd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)));
		if (!cancellation_fd_.Valid()) {
			const int error_number = errno;
			PamLog(token, pamh_, LOG_ERR, "Compare cancellation eventfd setup failed: {} ({})",
			       howdy::native::SystemErrorMessage(error_number).c_str(), error_number);
			return SystemErrorResult();
		}

		const auto compare_deadline = std::chrono::steady_clock::now() + hard_timeout_;
		pid_t      child_pid        = -1;
		int        raw_child_pidfd  = -1;
		int        raw_verdict_fd   = -1;
		// A child a failed or throwing spawn still handed back with its pidfd is ours: stop and
		// reap it through that pidfd. Without a pidfd it is left alone: the spawn contract stops
		// such a child itself, and reaping by bare PID could take a reused PID's process.
		const auto stop_handed_back_child = [this, &child_pid] noexcept -> void {
			if (child_pid > 0 && child_pidfd_.Valid()) {
				operations_.CancelAndReapCompareProcess(child_pid, child_pidfd_.Get());
			}
			child_pidfd_.Reset();
			compare_verdict_fd_.Reset();
		};
		int spawn_result = 0;
		try {
			spawn_result = operations_.SpawnCompareProcess(request, &child_pid, &raw_child_pidfd,
			                                               &raw_verdict_fd);
		} catch (...) {
			child_pidfd_.Reset(raw_child_pidfd);
			compare_verdict_fd_.Reset(raw_verdict_fd);
			stop_handed_back_child();
			throw;
		}
		// Owned from here on every path, including a failed spawn that still returned them.
		child_pidfd_.Reset(raw_child_pidfd);
		compare_verdict_fd_.Reset(raw_verdict_fd);

		if (spawn_result != 0 || child_pid <= 0) {
			if (spawn_result != 0) {
				PamLog(token, pamh_, LOG_ERR, "Unable to start Howdy: {} ({})",
				       howdy::native::SystemErrorMessage(spawn_result).c_str(), spawn_result);
			} else {
				PamLog(token, pamh_, LOG_ERR, "Unable to start Howdy: invalid child pid");
			}
			stop_handed_back_child();
			return {
			    .decision = PromptCoordinatorDecision::kCompareSpawnFailed,
			};
		}

		bool ask_pass = false;
		try {
			ask_pass = ConfigurePromptWorkaround(token);
			InitializeRunState(ask_pass);
		} catch (const std::exception &error) {
			PamLog(token, pamh_, LOG_ERR, "Prompt workaround setup failed: {}", error.what());
			CleanupSpawnedChild(token, child_pid, compare_deadline);
			return SystemErrorResult();
		} catch (...) {
			PamLog(token, pamh_, LOG_ERR,
			       "Prompt workaround setup failed with non-standard exception");
			CleanupSpawnedChild(token, child_pid, compare_deadline);
			return SystemErrorResult();
		}

		class WorkerShutdownGuard {
		public:
			WorkerShutdownGuard(PromptCoordinator       &coordinator,
			                    const CallerThreadToken &token) noexcept
			    : coordinator_(&coordinator)
			    , token_(token) {}

			WorkerShutdownGuard(const WorkerShutdownGuard &)                     = delete;
			auto operator=(const WorkerShutdownGuard &) -> WorkerShutdownGuard & = delete;
			WorkerShutdownGuard(WorkerShutdownGuard &&)                          = delete;
			auto operator=(WorkerShutdownGuard &&) -> WorkerShutdownGuard &      = delete;

			void Disarm() noexcept {
				coordinator_ = nullptr;
			}

			~WorkerShutdownGuard() {
				if (coordinator_ == nullptr) {
					return;
				}
				{
					std::scoped_lock const lock(coordinator_->mutex_);
					coordinator_->state_.cancellation_requested = true;
					coordinator_->state_.shutdown_requested     = true;
				}
				coordinator_->SignalCancellation(token_);
				coordinator_->condition_.notify_all();
			}

		private:
			PromptCoordinator       *coordinator_ = nullptr;
			const CallerThreadToken &token_;
		};

		std::jthread child_thread;
		try {
			child_thread =
			    std::jthread(&PromptCoordinator::CompareWorker, this, child_pid, compare_deadline);
		} catch (const std::exception &error) {
			PamLog(token, pamh_, LOG_ERR, "Failed to start compare wait worker: {}", error.what());
			CleanupSpawnedChild(token, child_pid, compare_deadline);
			return SystemErrorResult();
		}
		WorkerShutdownGuard worker_guard(*this, token);
		int                 pam_result = PAM_SUCCESS;
		if (ask_pass) {
			PublishPasswordCallEntered();
			pam_result = RequestPassword(token);
			PublishPasswordCallReturned(token);
		}

		worker_guard.Disarm();
		child_thread.join();
		// The worker has reaped the child; nothing borrows these any more.
		child_pidfd_.Reset();
		compare_verdict_fd_.Reset();
		const bool terminal_restore_failed =
		    native_prompt_ != nullptr && native_prompt_->TerminalRestoreFailed();
		const auto restore_result             = RestorePromptConversation(token);
		auto       result                     = BuildResult(ask_pass, pam_result);
		bool       cancellation_signal_failed = false;
		{
			std::scoped_lock const lock(mutex_);
			cancellation_signal_failed = state_.cancellation_signal_failed;
		}
		if (cancellation_signal_failed || terminal_restore_failed ||
		    restore_result != ConversationRestoreResult::kOriginalRestored) {
			result.decision   = PromptCoordinatorDecision::kPamResult;
			result.pam_status = PAM_SYSTEM_ERR;
		}
		return result;
	}

}  // namespace howdy::pam
