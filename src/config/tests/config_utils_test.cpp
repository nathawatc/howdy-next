#include "config_test/config_utils_test_support.hpp"
#include "config_test/dutch_locale.hpp"
#include "test_outcome.hpp"
#include "test_support.hpp"

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

#include <stdlib.h>
#include <unistd.h>

namespace {

	auto RunTests(std::string_view scenario, howdy::test::ConfigUtilsTestContext &context) -> int {
		if (scenario == "--dutch") {
			return howdy::test::RunWithDutchNumericLocale([&](const std::string &label) -> bool {
				return howdy::test::ExpectFloatWritePaths(context.config_path, label);
			});
		}
		if (scenario == "--proc-locks") {
			return howdy::test::RunConfigLockRaceTests(context);
		}
		if (scenario == "--permissions") {
			if (geteuid() == 0) {
				return howdy::test::Skip("config directory permission checks require non-root")
				    .exit_code;
			}
			return howdy::test::RunConfigPermissionTests(context) ? 0 : 1;
		}
		if (!howdy::test::Expect(scenario.empty(), "unknown config-utils scenario")) {
			return 1;
		}
		bool ok = howdy::test::RunConfigReadUpdateTests(context);
		ok &= howdy::test::RunConfigAtomicReplaceTests(context);
		ok &= howdy::test::RunConfigLockFailureTests(context);
		ok &= howdy::test::RunConfigAtomicReplaceTailTests(context);
		ok &= howdy::test::RunConfigPathSecurityTests(context);
		return ok ? 0 : 1;
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	namespace fs = std::filesystem;
	using howdy::test::Expect;

	std::string_view scenario;
	if (argc == 2) {
		scenario = std::span(argv, static_cast<std::size_t>(argc)).back();
	}
	if (!Expect(argc == 1 || !scenario.empty(),
	            "expected no argument or one config-utils scenario")) {
		return 1;
	}

	auto root = (fs::current_path() / "howdy-config-utils-XXXXXX").string();
	if (!Expect(mkdtemp(root.data()) != nullptr, "create unique config-utils root")) {
		return 1;
	}
	howdy::test::ConfigUtilsTestContext context{.temp_root = root};
	context.config_path    = context.temp_root / "config.ini";
	const int       result = RunTests(scenario, context);
	std::error_code ec;
	fs::remove_all(context.temp_root, ec);
	return Expect(!ec, "remove config-utils root") ? result : 1;
}
