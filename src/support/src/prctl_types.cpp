#include "support/prctl_types.hpp"

#include <sys/prctl.h>

namespace howdy::native {

	auto SystemPrctl([[maybe_unused]] void *context, int operation, PrctlArgument argument2,
	                 PrctlArgument argument3, PrctlArgument argument4, PrctlArgument argument5)
	    -> int {
		return prctl(operation, argument2, argument3, argument4, argument5);
	}

}  // namespace howdy::native
