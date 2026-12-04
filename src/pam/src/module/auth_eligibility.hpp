#pragma once

#include "config_schema/runtime_config.hpp"
#include "module/caller_thread.hpp"
#include "protocol/runtime_descriptor_message.hpp"
#include "runtime/lid_probe.hpp"

#include <cstdint>
#include <optional>
#include <string>

#include <security/pam_appl.h>

namespace howdy::pam::auth_eligibility {

	enum class ModelCondition : std::uint8_t {
		kUnchecked,
		kReady,
		kInvalidUser,
		kMissingModel,
		kInvalidStorage,
	};

	struct AuthenticationConditions {
		bool                          ssh_session     = false;
		howdy::pam::runtime::LidState lid_state       = howdy::pam::runtime::LidState::kUnknown;
		ModelCondition                model_condition = ModelCondition::kUnchecked;
	};

	enum class AuthenticationEligibility : std::uint8_t {
		kEligible,
		kDisabled,
		kSshSession,
		kClosedLid,
		kInvalidUser,
		kMissingModel,
		kInvalidModelStorage,
		kRuntimeError,
	};

	struct AuthenticationEligibilityResult {
		AuthenticationEligibility status = AuthenticationEligibility::kRuntimeError;
		std::string               error_message;
		std::string               diagnostic_message;
	};

	using SshSessionPresentFn = bool (*)(void *context, const CallerThreadToken &token,
	                                     pam_handle_t *pamh);
	using ReadLidStateFn      = howdy::pam::runtime::LidStateResult (*)(void *context);

	class AuthenticationEligibilityOperations {
	public:
		[[nodiscard]] static auto Create(void *context, SshSessionPresentFn ssh_session_present,
		                                 ReadLidStateFn read_lid_state)
		    -> std::optional<AuthenticationEligibilityOperations> {
			if (ssh_session_present == nullptr || read_lid_state == nullptr) {
				return std::nullopt;
			}
			return AuthenticationEligibilityOperations(context, ssh_session_present,
			                                           read_lid_state);
		}

		[[nodiscard]] auto SshSessionPresent(const CallerThreadToken &token,
		                                     pam_handle_t            *pamh) const -> bool {
			return ssh_session_present_(context_, token, pamh);
		}

		[[nodiscard]] auto ReadLidState() const -> howdy::pam::runtime::LidStateResult {
			return read_lid_state_(context_);
		}

	private:
		AuthenticationEligibilityOperations(void *context, SshSessionPresentFn ssh_session_present,
		                                    ReadLidStateFn read_lid_state)
		    : context_(context)
		    , ssh_session_present_(ssh_session_present)
		    , read_lid_state_(read_lid_state) {}

		void               *context_             = nullptr;
		SshSessionPresentFn ssh_session_present_ = nullptr;
		ReadLidStateFn      read_lid_state_      = nullptr;
	};

	// The model state the runtime session got from its opener or the auth helper.
	[[nodiscard]] auto
	ClassifyModelState(howdy::native::runtime_descriptor_message::ModelState state)
	    -> ModelCondition;

	// The user's model as the runtime session found it.
	struct UserModelFinding {
		ModelCondition condition = ModelCondition::kUnchecked;
		// Why it is not usable, when known; logged for invalid storage.
		std::string message;
	};

	[[nodiscard]] auto ProductionAuthenticationEligibilityOperations()
	    -> AuthenticationEligibilityOperations;

	[[nodiscard]] auto DecideAuthenticationEligibility(const howdy::native::RuntimeConfig &config,
	                                                   const AuthenticationConditions &conditions)
	    -> AuthenticationEligibilityResult;

	[[nodiscard]] auto
	EvaluateAuthenticationEligibility(const CallerThreadToken &token, pam_handle_t *pamh,
	                                  const howdy::native::RuntimeConfig &config,
	                                  const char *username, const UserModelFinding &model,
	                                  const AuthenticationEligibilityOperations &operations)
	    -> AuthenticationEligibilityResult;

}  // namespace howdy::pam::auth_eligibility
