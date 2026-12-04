#pragma once

namespace howdy::native {

	// prctl(2) is variadic and its optional arguments use the native unsigned-long ABI width.
	using PrctlArgument = decltype(0UL);

	using PrctlFn = int (*)(void *context, int operation, PrctlArgument argument2,
	                        PrctlArgument argument3, PrctlArgument argument4,
	                        PrctlArgument argument5);

	auto SystemPrctl(void *context, int operation, PrctlArgument argument2, PrctlArgument argument3,
	                 PrctlArgument argument4, PrctlArgument argument5) -> int;

}  // namespace howdy::native
