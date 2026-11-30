#pragma once

#include "cli/config/edit_session.hpp"
#include "command_catalog/command_invocation.hpp"

namespace howdy::native::config_internal {

	auto ConfigMainWithDependencies(const CommandInvocation      &invocation,
	                                const ConfigEditDependencies &dependencies) -> int;

}  // namespace howdy::native::config_internal
