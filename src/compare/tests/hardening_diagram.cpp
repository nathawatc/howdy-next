#include "base/state_table.hpp"
#include "entrypoint/hardening_states.hpp"

#include <iostream>

auto main() -> int {
	namespace detail = howdy::native::compare_entrypoint_private;
	std::cout << howdy::native::RenderMermaid(detail::kCompareHardening,
	                                          detail::HardeningStateName);
	return 0;
}
