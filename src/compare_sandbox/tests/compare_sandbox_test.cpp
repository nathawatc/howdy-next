#include "base/strong_types.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "compare_sandbox_test_groups.hpp"
#include "compare_sandbox_testing/forge_proofs.hpp"
#include "test_support.hpp"

#include <expected>
#include <span>
#include <string_view>
#include <utility>

auto main(int argc, char **argv) -> int {
	if (argc != 1) {
		return argc == 2 && std::string_view(std::span(argv, 2U).back()) == "--tracing"
		           ? RunLiveTracingTest()
				   : 1;
	}
	using howdy::native::ApplyCompareSandbox;
	using howdy::native::CompareSandboxProofTestAccess;
	using howdy::native::CompareSandboxStatus;
	using howdy::native::TimeoutSeconds;
	auto       tracing = CompareSandboxProofTestAccess::ForgeForTest();
	const auto apply   = [&]
	    -> std::expected<howdy::native::SandboxLimitsProof, howdy::native::CompareSandboxResult> {
		return ApplyCompareSandbox(tracing, TimeoutSeconds{1});
	};
	[[maybe_unused]] const auto owner  = std::move(tracing);
	const auto                  result = apply();
	bool ok = howdy::test::Expect(!result && result.error().status ==
	                                             CompareSandboxStatus::kInvalidDependencies,
	                              "sandbox refuses a moved-from tracing proof");
	ok &= RunCompareSandboxLimitTests();
	ok &= RunCompareSandboxTracingTests();
	return ok ? 0 : 1;
}
