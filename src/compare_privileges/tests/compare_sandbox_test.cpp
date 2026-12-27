#include "compare_test/compare_sandbox_test_groups.hpp"

#include <cstddef>
#include <cstdlib>
#include <span>
#include <string_view>

auto main(int argc, char **argv) -> int {
	const auto arguments =
	    std::span(argv, argc > 0 ? static_cast<std::size_t>(argc) : std::size_t{0});
	if (arguments.size() == 1) {
		return RunCompareSandboxSeccompTests() ? 0 : 1;
	}
	if (arguments.size() == 2) {
		const std::string_view mode(arguments.back());
		if (mode != "--live" && mode != "--emulated") {
			return 1;
		}
		if (const int build = CheckSeccompProbeBuild(); build != 0) {
			return build;
		}
		return mode == "--live" ? RunLiveSeccompTests() : RunEmulatedSeccompTests();
	}
	if (arguments.size() == 3 &&
	    std::string_view(arguments.subspan(1).front()) == "--seccomp-probe") {
		std::_Exit(RunCompareSandboxSeccompProbe(arguments.back()));
	}
	return 1;
}
