#include "atomic_files/commit_states.hpp"
#include "base/state_table.hpp"

#include <iostream>

auto main() -> int {
	namespace detail = howdy::native::atomic_files_detail;
	std::cout << howdy::native::RenderMermaid(detail::kCommitStates, detail::CommitStateName);
	return 0;
}
