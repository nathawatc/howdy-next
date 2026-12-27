#include "auth_helper_test/auth_helper_test_groups.hpp"
#include "test_support.hpp"

#include <filesystem>
#include <string>
#include <system_error>

#include <unistd.h>

using howdy::test::Expect;

auto main() -> int {
	namespace fs = std::filesystem;

	bool       ok = RunAuthHelperDiagnosticsTests();
	const auto temp_root =
	    fs::current_path() / ("howdy-auth-helper-test-" + std::to_string(getpid()));
	std::error_code ec;
	fs::remove_all(temp_root, ec);
	if (!Expect(!ec && fs::create_directory(temp_root, ec), "create clean auth-helper temp root")) {
		return 1;
	}
	ok &= RunAuthHelperDescriptorTests(temp_root);

	fs::remove_all(temp_root, ec);
	ok &= Expect(!ec, "clean auth-helper temp root");
	return ok ? 0 : 1;
}
