#include "test_outcome.hpp"

#include <span>
#include <string_view>
#include <type_traits>

static_assert(!std::is_convertible_v<decltype(howdy::test::Skip("probe")), bool>);

auto main(int argc, char **argv) -> int {
	if (argc != 2) {
		return 2;
	}
	const std::string_view mode(std::span(argv, 2U).back());
	if (mode == "skip" || mode == "failure-first") {
		return howdy::test::Skip("fixture prerequisite unavailable", mode == "skip").exit_code;
	}
	if (mode == "empty-reason") {
		return howdy::test::Skip("").exit_code;
	}
	if (mode == "swallowed" || mode == "swallowed-failure") {
		(void)howdy::test::Skip("discarded prerequisite", mode == "swallowed");
		return 0;
	}
	return mode == "pass" ? 0 : 1;
}
