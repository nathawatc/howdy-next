#pragma once

#include "module/caller_thread.hpp"
#include "module/pam_options.hpp"

#include <security/pam_modules.h>

namespace howdy::pam {

	using AuthenticateFn = int (*)(void *context, const CallerThreadToken &token,
	                               pam_handle_t *pamh, PamModuleArguments arguments,
	                               bool request_auth_token);

	struct EntrypointDependencies {
		void          *context      = nullptr;
		AuthenticateFn authenticate = nullptr;
	};

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	RunAuthenticationEntrypoint(pam_handle_t *pamh, PamModuleArguments arguments,
	                            bool                          request_auth_token,
	                            const EntrypointDependencies &dependencies) noexcept -> int;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	RunPamAuthenticate(pam_handle_t *pamh, int flags, int argc, const char **argv,
	                   const EntrypointDependencies &dependencies) noexcept -> int;

}  // namespace howdy::pam
