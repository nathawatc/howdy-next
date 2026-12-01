#pragma once

#include "module/auth_eligibility.hpp"
#include "module/caller_thread.hpp"
#include "module/pam_options.hpp"
#include "prompt/pam_conversation.hpp"
#include "prompt/prompt_coordinator.hpp"
#include "runtime/runtime_session.hpp"

#include <functional>
#include <string>

#include <security/pam_appl.h>

#include <sys/types.h>

namespace howdy::pam::auth_flow {

	using ConversationFn = std::function<int(const howdy::pam::ConversationMessage &)>;

	struct IdentifyDependencies {
		RuntimeSessionOperations                                          runtime_session;
		PromptCoordinatorOperations                                       prompt_coordinator;
		howdy::pam::auth_eligibility::AuthenticationEligibilityOperations eligibility;
		// Owner the runtime config and model descriptors must have: root in production.
		uid_t runtime_owner_uid = 0;
	};

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	IdentifyWithDependencies(const CallerThreadToken &token, pam_handle_t *pamh,
	                         PamModuleArguments arguments, bool ask_auth_tok,
	                         const IdentifyDependencies &dependencies) -> int;

	__attribute__((visibility("hidden"))) void
	SendConversationMessage(const CallerThreadToken &token, pam_handle_t *pamh,
	                        const ConversationFn &conv_function, int msg_type,
	                        const std::string &message);

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	AuthTokenPresent(const CallerThreadToken &token, pam_handle_t *pamh) -> bool;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	HowdyError(const CallerThreadToken &token, pam_handle_t *pamh, int status,
	           const ConversationFn &conv_function) -> int;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	HowdyStatus(const CallerThreadToken &token, pam_handle_t *pamh, const char *username,
	            int status, const howdy::native::RuntimeConfig &config,
	            const ConversationFn &conv_function) -> int;

}  // namespace howdy::pam::auth_flow
