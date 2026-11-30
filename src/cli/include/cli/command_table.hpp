#pragma once

#include "command_catalog/command_mains.hpp"

namespace howdy::native {

	// The production entrypoint of every catalog command that has one.
	[[nodiscard]] auto ProductionCommandMains() -> CommandMains;

}  // namespace howdy::native
