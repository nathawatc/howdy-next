#pragma once

#include "module/caller_thread.hpp"
#include "module/entrypoint.hpp"
#include "prompt/prompt_coordinator.hpp"
#include "runtime/compare_process.hpp"

namespace howdy::pam {

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	ProductionPromptCoordinatorOperations(compare_process::Operations &compare_operations)
	    -> PromptCoordinatorOperations;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	ProductionAuthenticate(void *context, const CallerThreadToken &token, pam_handle_t *pamh,
	                       PamModuleArguments arguments, bool request_auth_token) -> int;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	ProductionEntrypointDependencies() noexcept -> EntrypointDependencies;

}  // namespace howdy::pam
