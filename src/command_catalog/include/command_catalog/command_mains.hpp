#pragma once

#include "command_catalog/command_catalog.hpp"
#include "command_catalog/command_invocation.hpp"

#include <array>
#include <cstddef>

namespace howdy::native {

	// One entrypoint per catalog command, indexed by CommandId; null for commands without one.
	// cli fills it (ProductionCommandMains) and app dispatches through it, so neither depends on
	// the other.
	using CommandMain  = int (*)(const CommandInvocation &invocation);
	using CommandMains = std::array<CommandMain, static_cast<std::size_t>(CommandId::kCount)>;

}  // namespace howdy::native
