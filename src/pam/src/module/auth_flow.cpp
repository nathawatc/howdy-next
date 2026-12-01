#include "module/auth_flow.hpp"

#include "base/bit_flags.hpp"
#include "config/runtime_config_loader.hpp"
#include "config_schema/runtime_config.hpp"
#include "install_paths/install_paths.hpp"
#include "module/auth_eligibility.hpp"
#include "module/auth_flow/states.hpp"
#include "module/caller_thread.hpp"
#include "module/confirmation_message.hpp"
#include "module/pam_options.hpp"
#include "module/status_mapping.hpp"
#include "module/translation.hpp"
#include "prompt/pam_conversation.hpp"
#include "prompt/prompt_coordinator.hpp"
#include "protocol/compare_exit.hpp"
#include "runtime/compare_launch.hpp"
#include "runtime/runtime_session.hpp"

#include <chrono>
#include <string>
#include <string_view>

#include <libintl.h>
#include <stdlib.h>

#include <security/pam_modules.h>

#include <sys/syslog.h>

namespace {
	// Covers exec, model loading, and camera setup before configured scan timeout begins.
	constexpr auto kCompareStartupGrace = std::chrono::seconds(3);

	using howdy::native::CompareExit;
	using howdy::pam::CallerThreadToken;
	using howdy::pam::PamLog;
	using howdy::pam::auth_flow::ConversationFn;

	auto CompareStatusIs(int status, CompareExit exit_code) -> bool {
		return WIFEXITED(status) && WEXITSTATUS(status) == static_cast<int>(exit_code);
	}

	auto GetUsername(const CallerThreadToken &token, pam_handle_t *pamh, const char **username)
	    -> int {
		if (!token.Check()) {
			return PAM_SYSTEM_ERR;
		}
		const int result = pam_get_user(pamh, username, nullptr);
		if (result != PAM_SUCCESS || *username == nullptr || std::string_view(*username).empty()) {
			PamLog(token, pamh, LOG_ERR, "Unable to determine the user.");
			return result == PAM_SUCCESS ? PAM_USER_UNKNOWN : result;
		}
		return PAM_SUCCESS;
	}

	void SendDetectionNotice(const CallerThreadToken &token, pam_handle_t *pamh,
	                         const howdy::native::RuntimeConfig &config,
	                         const ConversationFn               &conv_function) {
		if (!token.Check()) {
			return;
		}
		if (!config.core.detection_notice) {
			return;
		}
		const int result = conv_function({
		    .style = PAM_TEXT_INFO,
		    .text  = howdy::pam::Translate("Starting face verification"),
		});
		if (result != PAM_SUCCESS) {
			PamLog(token, pamh, LOG_ERR, "Unable to show the detection notice.");
		}
	}

	auto MapPromptResult(const CallerThreadToken &token, pam_handle_t *pamh,
	                     const howdy::pam::PromptCoordinatorResult &result, const char *username,
	                     const howdy::native::RuntimeConfig &config,
	                     const ConversationFn               &conv_function) -> int {
		switch (result.decision) {
			case howdy::pam::PromptCoordinatorDecision::kPamResult:
				return result.pam_status != PAM_SUCCESS ? result.pam_status : PAM_IGNORE;
			case howdy::pam::PromptCoordinatorDecision::kPasswordFallback:
				return result.pam_status != PAM_SUCCESS
				           ? howdy::pam::auth_flow::HowdyStatus(token, pamh, username,
						                                        result.compare_status, config,
						                                        conv_function)
						   : PAM_IGNORE;
			case howdy::pam::PromptCoordinatorDecision::kHowdyResult:
				return howdy::pam::auth_flow::HowdyStatus(
				    token, pamh, username, result.compare_status, config, conv_function);
			case howdy::pam::PromptCoordinatorDecision::kCompareSpawnFailed:
			case howdy::pam::PromptCoordinatorDecision::kAlreadyRun:
				return PAM_SYSTEM_ERR;
		}
		return PAM_SYSTEM_ERR;
	}

}  // namespace

namespace howdy::pam::auth_flow {

	auto SendConversationMessage(const CallerThreadToken &token, pam_handle_t *pamh,
	                             const ConversationFn &conv_function, int msg_type,
	                             const std::string &message) -> void {
		if (!token.Check()) {
			return;
		}
		const int result = conv_function({.style = msg_type, .text = message});
		if (result != PAM_SUCCESS) {
			PamLog(token, pamh, LOG_WARNING, "Could not send PAM status message: {}", result);
		}
	}

	auto AuthTokenPresent(const CallerThreadToken &token, pam_handle_t *pamh) -> bool {
		if (!token.Check()) {
			return false;
		}
		const void *auth_token = nullptr;
		const int   result     = pam_get_item(pamh, PAM_AUTHTOK, &auth_token);
		return result == PAM_SUCCESS && auth_token != nullptr;
	}

	auto HowdyError(const CallerThreadToken &token, pam_handle_t *pamh, int status,
	                const ConversationFn &conv_function) -> int {
		if (!token.Check()) {
			return PAM_SYSTEM_ERR;
		}
		const auto decision = MapCompareWaitStatus(status);
		if (decision.conversation_kind == ConversationKind::kError) {
			SendConversationMessage(token, pamh, conv_function, PAM_ERROR_MSG,
			                        decision.conversation_message);
		}

		if (CompareStatusIs(status, CompareExit::kNoFaceModel)) {
			PamLog(token, pamh, LOG_NOTICE, decision.log_message.c_str());
		} else if (WIFEXITED(status)) {
			PamLog(token, pamh, LOG_ERR, decision.log_message.c_str());
		} else if (WIFSIGNALED(status)) {
			PamLog(token, pamh, LOG_ERR, "{} ({})", decision.log_message.c_str(), WTERMSIG(status));
		}

		return PAM_AUTH_ERR;
	}

	auto HowdyStatus(const CallerThreadToken &token, pam_handle_t *pamh, const char *username,
	                 int status, const howdy::native::RuntimeConfig &config,
	                 const ConversationFn &conv_function) -> int {
		if (!token.Check()) {
			return PAM_SYSTEM_ERR;
		}
		if (!CompareStatusIs(status, CompareExit::kSuccess)) {
			return HowdyError(token, pamh, status, conv_function);
		}

		if (!config.core.no_confirmation) {
			SendConversationMessage(token, pamh, conv_function, PAM_TEXT_INFO,
			                        BuildConfirmationMessage(username));
		}

		PamLog(token, pamh, LOG_INFO, kFaceVerificationSucceededMessage);
		return PAM_SUCCESS;
	}

	namespace {

		void LogEligibilityResult(
		    const CallerThreadToken &token, pam_handle_t *pamh,
		    const howdy::pam::auth_eligibility::AuthenticationEligibilityResult &result) {
			using howdy::pam::auth_eligibility::AuthenticationEligibility;

			if (!result.diagnostic_message.empty()) {
				PamLog(token, pamh, LOG_ERR, result.diagnostic_message.c_str());
			}

			switch (result.status) {
				case AuthenticationEligibility::kEligible:
					return;
				case AuthenticationEligibility::kDisabled:
					PamLog(token, pamh, LOG_INFO, "Face verification skipped: Howdy is disabled");
					return;
				case AuthenticationEligibility::kSshSession:
					PamLog(token, pamh, LOG_INFO, "Face verification skipped for SSH session");
					return;
				case AuthenticationEligibility::kClosedLid:
					PamLog(token, pamh, LOG_INFO, "Face verification skipped: lid is closed");
					return;
				case AuthenticationEligibility::kInvalidUser:
					PamLog(token, pamh, LOG_WARNING, "Face verification skipped: invalid username");
					return;
				case AuthenticationEligibility::kMissingModel:
					PamLog(token, pamh, LOG_WARNING,
					       "Face verification skipped: no enrolled face model");
					return;
				case AuthenticationEligibility::kInvalidModelStorage:
					// The auth helper logs its own reason and sends none, so say why here too.
					if (result.error_message.empty()) {
						PamLog(token, pamh, LOG_ERR,
						       "Face verification skipped: user model storage is invalid");
					} else {
						PamLog(token, pamh, LOG_ERR, result.error_message.c_str());
					}
					return;
				case AuthenticationEligibility::kRuntimeError:
					if (result.error_message.empty()) {
						PamLog(token, pamh, LOG_ERR, "Authentication eligibility failed");
					} else {
						PamLog(token, pamh, LOG_ERR, result.error_message.c_str());
					}
					return;
			}
		}

	}  // namespace

	auto IdentifyWithDependencies(const CallerThreadToken &token, pam_handle_t *pamh,
	                              PamModuleArguments arguments, bool ask_auth_tok,
	                              const IdentifyDependencies &dependencies) -> int {
		using state::TraceAuthFlow;
		using enum state::AuthFlowState;
		if (!token.Check() || pamh == nullptr) {
			TraceAuthFlow<kBegin, kRefused>();
			return PAM_SYSTEM_ERR;
		}
		// Custom install prefixes require Howdy's domain to map to its configured locale directory.
		bindtextdomain(howdy::pam::kGettextDomain, LOCALEDIR);

		const char *username = nullptr;
		int         pam_res  = GetUsername(token, pamh, &username);
		if (pam_res != PAM_SUCCESS) {
			TraceAuthFlow<kBegin, kRefused>();
			return pam_res;
		}

		TraceAuthFlow<kBegin, kUserKnown>();
		howdy::pam::RuntimeSession runtime_session(
		    {.config_path = kConfiguredConfigPath, .user_models_dir = kConfiguredUserModelsDir},
		    dependencies.runtime_owner_uid, dependencies.runtime_session);

		const auto runtime_result = runtime_session.LoadForUser(username);
		if (runtime_result.status == howdy::pam::RuntimeSessionLoadStatus::kOpenFailed ||
		    runtime_result.status == howdy::pam::RuntimeSessionLoadStatus::kAlreadyLoaded) {
			if (!runtime_result.error_message.empty()) {
				PamLog(token, pamh, LOG_ERR, runtime_result.error_message.c_str());
			}
			TraceAuthFlow<kUserKnown, kRefused>();
			return PAM_SYSTEM_ERR;
		}

		if (!howdy::pam::RuntimeSessionLoadSucceeded(runtime_result) ||
		    !runtime_result.config_result.config.has_value()) {
			PamLog(token, pamh, LOG_ERR, runtime_result.config_result.error_message.c_str());
			TraceAuthFlow<kUserKnown, kRefused>();
			return PAM_SYSTEM_ERR;
		}
		const auto &config = *runtime_result.config_result.config;

		const auto coordinator_timeout = howdy::pam::PromptCoordinatorTimeout::Create(
		    std::chrono::seconds(config.video.timeout) + kCompareStartupGrace);
		if (!coordinator_timeout.has_value()) {
			TraceAuthFlow<kUserKnown, kRefused>();
			return PAM_SYSTEM_ERR;
		}

		TraceAuthFlow<kUserKnown, kRuntimeReady>();
		const auto eligibility_result =
		    howdy::pam::auth_eligibility::EvaluateAuthenticationEligibility(
		        token, pamh, config, username,
		        {
		            .condition = howdy::pam::auth_eligibility::ClassifyModelState(
		                runtime_session.ModelState()),
		            .message = runtime_session.ModelMessage(),
		        },
		        dependencies.eligibility);
		LogEligibilityResult(token, pamh, eligibility_result);
		pam_res = MapAuthenticationEligibility(eligibility_result);
		if (pam_res != PAM_SUCCESS) {
			TraceAuthFlow<kRuntimeReady, kSkipped>();
			return pam_res;
		}

		TraceAuthFlow<kRuntimeReady, kEligible>();
		howdy::pam::PamConversation conversation;
		pam_res = howdy::pam::PamConversation::Acquire(token, pamh, &conversation);
		if (pam_res != PAM_SUCCESS) {
			TraceAuthFlow<kEligible, kRefused>();
			return pam_res;
		}
		// PAM_SILENT asks for no informational or error messages. The password prompt does not
		// go through this function, so it is unaffected.
		const bool           silent = howdy::native::HasAnyBits(arguments.flags, PAM_SILENT);
		const ConversationFn conv_function =
		    [&conversation, &token,
			 silent](const howdy::pam::ConversationMessage &message) noexcept -> int {
			return silent ? PAM_SUCCESS : conversation.Send(token, message);
		};

		TraceAuthFlow<kEligible, kPromptReady>();
		SendDetectionNotice(token, pamh, config, conv_function);

		const PamOptions pam_options         = ParsePamOptions(arguments);
		const bool       existing_auth_token = auth_flow::AuthTokenPresent(token, pamh);

		howdy::pam::PromptCoordinator coordinator(
		    pamh, pam_options.workaround, ask_auth_tok, existing_auth_token,
		    dependencies.prompt_coordinator, *coordinator_timeout);

		const howdy::pam::CompareLaunchRequest compare_request = {
		    .username  = username,
		    .config_fd = runtime_session.ConfigFd(),
		    .model_fd  = runtime_session.ModelFd(),
		};

		const int result = MapPromptResult(token, pamh, coordinator.Run(token, compare_request),
		                                   username, config, conv_function);
		if (result == PAM_SYSTEM_ERR) {
			TraceAuthFlow<kPromptReady, kRefused>();
		} else {
			TraceAuthFlow<kPromptReady, kComplete>();
		}
		return result;
	}

}  // namespace howdy::pam::auth_flow
