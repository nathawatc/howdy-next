#pragma once

#include "base/absolute_path.hpp"
#include "command_catalog/command_invocation.hpp"
#include "config/config_utils.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "support/file_security/validation_root.hpp"

namespace howdy::native::set_internal {

	using ResolveConfigPathFn = RuntimePathResult (*)(void *context);

	using UpdateConfigValueFn = ConfigWriteResult (*)(void                    *context,
	                                                  const AbsolutePath      &config_path,
	                                                  const ConfigValueUpdate &update);

	struct SetDependencies {
		void               *context             = nullptr;
		ResolveConfigPathFn resolve_config_path = nullptr;
		UpdateConfigValueFn update_config_value = nullptr;
	};

	[[nodiscard]] auto SetMainWithDependencies(const CommandInvocation &invocation,
	                                           const SetDependencies   &dependencies) -> int;

	auto SetMainWithValidationRoot(const CommandInvocation               &invocation,
	                               file_security_internal::ValidationRoot validation_root) -> int;

}  // namespace howdy::native::set_internal
