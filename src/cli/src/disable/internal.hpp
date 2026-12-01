#pragma once

#include "base/absolute_path.hpp"
#include "command_catalog/command_invocation.hpp"
#include "config/config_utils.hpp"
#include "config/runtime_config_loader.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "support/file_security/validation_root.hpp"

namespace howdy::native::disable_internal {

	using ResolveConfigPathFn = RuntimePathResult (*)(void *context);

	using LoadRuntimeConfigFn =
	    howdy::native::RuntimeConfigLoadResult (*)(void *context, const AbsolutePath &config_path);

	using UpdateConfigValueFn = ConfigWriteResult (*)(void                    *context,
	                                                  const AbsolutePath      &config_path,
	                                                  const ConfigValueUpdate &update);

	struct DisableDependencies {
		void               *context             = nullptr;
		ResolveConfigPathFn resolve_config_path = nullptr;
		LoadRuntimeConfigFn load_runtime_config = nullptr;
		UpdateConfigValueFn update_config_value = nullptr;
	};

	[[nodiscard]] auto DisableMainWithDependencies(const CommandInvocation   &invocation,
	                                               const DisableDependencies &dependencies) -> int;

	auto DisableMainWithValidationRoot(const CommandInvocation               &invocation,
	                                   file_security_internal::ValidationRoot validation_root)
	    -> int;

}  // namespace howdy::native::disable_internal
