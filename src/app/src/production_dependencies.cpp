#include "app/howdy.hpp"
#include "command_catalog/command_mains.hpp"
#include "support/invoking_user.hpp"

#include <unistd.h>

#include <sys/types.h>

namespace howdy::native {

	namespace {

		auto ResolveInvokingIdentityDependency([[maybe_unused]] void *context)
		    -> InvokingIdentityResult {
			return ResolveInvokingIdentity();
		}

		auto EffectiveUid([[maybe_unused]] void *context) -> uid_t {
			return geteuid();
		}

	}  // namespace

	auto ProductionHowdyDependencies(CommandMains command_mains) -> HowdyDependencies {
		return {
		    .resolve_invoking_identity = ResolveInvokingIdentityDependency,
		    .effective_uid             = EffectiveUid,
		    .command_mains             = command_mains,
		};
	}

}  // namespace howdy::native
