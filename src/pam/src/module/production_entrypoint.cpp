#include "module/production_entrypoint.hpp"

#include "base/error_message.hpp"
#include "module/auth_eligibility.hpp"
#include "module/auth_flow.hpp"
#include "module/caller_thread.hpp"
#include "module/entrypoint.hpp"
#include "module/pam_options.hpp"
#include "pam/entrypoint.hpp"
#include "prompt/native_prompt_conversation.hpp"
#include "prompt/observed_prompt_conversation.hpp"
#include "prompt/prompt_coordinator.hpp"
#include "prompt/prompt_submitter.hpp"
#include "runtime/compare_launch.hpp"
#include "runtime/compare_process.hpp"
#include "runtime/runtime_session.hpp"

#include <cerrno>
#include <memory>
#include <stdexcept>

#include <unistd.h>

#include <security/pam_ext.h>

#include <sys/syslog.h>
#include <sys/types.h>

namespace {

	auto InputPromptPreflight(void *context) -> bool {
		(void)context;
		if (euidaccess(howdy::pam::kUinputDevicePath, W_OK | R_OK) != 0) {
			const int access_errno = errno;
			syslog(LOG_AUTHPRIV | LOG_ERR,
			       "pam_howdy: Input prompt workaround unavailable: %s (%d)",
			       howdy::native::SystemErrorMessage(access_errno).c_str(), access_errno);
			return false;
		}
		return true;
	}

	auto RequestAuthToken(void *context, const howdy::pam::CallerThreadToken &token,
	                      pam_handle_t *pamh) -> int {
		(void)context;
		const char *auth_tok_ptr = nullptr;
		return token.Check() ? pam_get_authtok(pamh, PAM_AUTHTOK, &auth_tok_ptr, nullptr)
		                     : PAM_SYSTEM_ERR;
	}

	auto CreatePromptSubmitter(void *context) -> std::unique_ptr<howdy::pam::PromptSubmitter> {
		(void)context;
		return howdy::pam::CreateUinputPromptSubmitter();
	}

	auto CreateNativePrompt(void *context, const howdy::pam::CallerThreadToken &token,
	                        pam_handle_t *pamh) -> std::unique_ptr<NativePrompt> {
		(void)context;
		return std::make_unique<NativePromptConversation>(token, pamh);
	}

	auto CreateSecretPromptConversation(void *context, const howdy::pam::CallerThreadToken &token,
	                                    pam_handle_t                    *pamh,
	                                    howdy::pam::SecretPromptObserver observer)
	    -> std::unique_ptr<howdy::pam::SecretPromptConversation> {
		(void)context;
		return std::make_unique<howdy::pam::ObservedPromptConversation>(token, pamh, observer);
	}

	auto SpawnCompareProcess(void *context, const howdy::pam::CompareLaunchRequest &request,
	                         pid_t *child_pid, int *child_pidfd, int *verdict_fd) -> int {
		auto const *operations = static_cast<howdy::pam::compare_process::Operations *>(context);
		if (operations == nullptr) {
			return EINVAL;
		}
		return howdy::pam::compare_process::Spawn(request, child_pid, child_pidfd, verdict_fd,
		                                          *operations);
	}

	void CancelAndReapCompareProcess(void *context, pid_t child_pid, int child_pidfd) noexcept {
		(void)context;
		howdy::pam::compare_process::CancelAndReap(child_pid, child_pidfd);
	}

	auto ProductionIdentifyDependencies() -> howdy::pam::auth_flow::IdentifyDependencies {
		static auto compare_operations = howdy::pam::compare_process::ProductionOperations();
		return {
		    .runtime_session = howdy::pam::ProductionRuntimeSessionOperations(),
		    .prompt_coordinator =
		        howdy::pam::ProductionPromptCoordinatorOperations(compare_operations),
		    .eligibility =
		        howdy::pam::auth_eligibility::ProductionAuthenticationEligibilityOperations(),
		    .runtime_owner_uid = 0,
		};
	}

}  // namespace

namespace howdy::pam {

	auto ProductionAuthenticate(void *context, const CallerThreadToken &token, pam_handle_t *pamh,
	                            PamModuleArguments arguments, bool request_auth_token) -> int {
		(void)context;
		return auth_flow::IdentifyWithDependencies(token, pamh, arguments, request_auth_token,
		                                           ProductionIdentifyDependencies());
	}

	auto ProductionPromptCoordinatorOperations(compare_process::Operations &compare_operations)
	    -> PromptCoordinatorOperations {
		auto operations = PromptCoordinatorOperations::Create(
		    &compare_operations, SpawnCompareProcess, compare_process::Wait,
		    CancelAndReapCompareProcess, InputPromptPreflight, CreatePromptSubmitter,
		    CreateNativePrompt, CreateSecretPromptConversation, RequestAuthToken);
		if (!operations.has_value()) {
			throw std::logic_error("Failed to create production prompt coordinator operations");
		}
		return *operations;
	}

	auto ProductionEntrypointDependencies() noexcept -> EntrypointDependencies {
		return {
		    .context      = nullptr,
		    .authenticate = ProductionAuthenticate,
		};
	}

	auto PamAuthenticate(pam_handle_t *pamh, int flags, int argc, const char **argv) noexcept
	    -> int {
		return RunPamAuthenticate(pamh, flags, argc, argv, ProductionEntrypointDependencies());
	}

}  // namespace howdy::pam
