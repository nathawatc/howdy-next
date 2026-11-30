#pragma once

#include "command_catalog/command_mains.hpp"
#include "support/invoking_user.hpp"

#include <sys/types.h>

namespace howdy::native {

	struct HowdyDependencies {
		void *context                                                      = nullptr;
		InvokingIdentityResult (*resolve_invoking_identity)(void *context) = nullptr;
		uid_t (*effective_uid)(void *context)                              = nullptr;
		CommandMains command_mains{};
	};

	// The real invoking-identity and effective-UID lookups around `command_mains`.
	[[nodiscard]] auto ProductionHowdyDependencies(CommandMains command_mains) -> HowdyDependencies;

	[[nodiscard]] auto HowdyMainWithDependencies(int argc, char **argv,
	                                             const HowdyDependencies &dependencies) -> int;

	using HowdyDispatchFn = int (*)(int argc, char **argv);

	auto RunHowdyEntrypoint(int argc, char **argv, HowdyDispatchFn dispatch) -> int;

}  // namespace howdy::native
