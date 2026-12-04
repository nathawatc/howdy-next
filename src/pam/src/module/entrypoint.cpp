#include "module/entrypoint.hpp"

#include "module/caller_thread.hpp"
#include "module/pam_options.hpp"
#include "runtime/message_locale.hpp"

#include <exception>

#include <sys/syslog.h>

namespace howdy::pam {

	auto RunAuthenticationEntrypoint(pam_handle_t *pamh, PamModuleArguments arguments,
	                                 bool                          request_auth_token,
	                                 const EntrypointDependencies &dependencies) noexcept -> int {
		const CallerThreadToken   token;
		ScopedMessageLocale const message_locale;
		try {
			if (dependencies.authenticate == nullptr) {
				return PAM_SYSTEM_ERR;
			}
			return dependencies.authenticate(dependencies.context, token, pamh, arguments,
			                                 request_auth_token);
		} catch (const std::exception &error) {
			PamLog(token, pamh, LOG_ERR, "Unhandled C++ exception in pam_sm_authenticate: {}",
			       error.what());
			return PAM_SYSTEM_ERR;
		} catch (...) {
			PamLog(token, pamh, LOG_ERR, "Unhandled non-standard exception in pam_sm_authenticate");
			return PAM_SYSTEM_ERR;
		}
	}

	auto RunPamAuthenticate(pam_handle_t *pamh, int flags, int argc, const char **argv,
	                        const EntrypointDependencies &dependencies) noexcept -> int {
		return RunAuthenticationEntrypoint(pamh,
		                                   {
		                                       .flags = flags,
		                                       .argc  = argc,
		                                       .argv  = argv,
		                                   },
		                                   true, dependencies);
	}

}  // namespace howdy::pam
