#include "base/state_table.hpp"
#include "request_states.hpp"

#include <iostream>

auto main() -> int {
	namespace detail = howdy::native::auth_helper::command;
	std::cout << howdy::native::RenderMermaid(detail::kAuthHelperRequest, detail::RequestStateName);
	return 0;
}
