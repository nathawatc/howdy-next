#include "base/state_table.hpp"
#include "module/auth_flow/states.hpp"
#include "runtime/child_process/states.hpp"

#include <cstddef>
#include <iostream>
#include <span>
#include <string_view>

auto main(int argc, char **argv) -> int {
	if (argc != 2 || argv == nullptr) {
		return 1;
	}
	namespace detail                 = howdy::pam::state;
	const auto             arguments = std::span(argv, std::size_t{2});
	const std::string_view table     = arguments.back();
	if (table == "auth") {
		std::cout << howdy::native::RenderMermaid(
		    detail::kAuthFlow, [](detail::AuthFlowState state) -> std::string_view {
			    return detail::Name(state);
		    });
		return 0;
	}
	if (table == "child") {
		std::cout << howdy::native::RenderMermaid(
		    detail::kChildLifecycle, [](detail::ChildLifecycleState state) -> std::string_view {
			    return detail::Name(state);
		    });
		return 0;
	}
	return 1;
}
