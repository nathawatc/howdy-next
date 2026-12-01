#include "compare_privileges/hardening_proofs.hpp"
#include "compare_privileges/privileges.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "compare_sandbox_testing/forge_proofs.hpp"
#include "compare_test/compare_privileges_test_groups.hpp"
#include "privileges/dependencies.hpp"
#include "test_support.hpp"

#include <array>
#include <expected>
#include <type_traits>
#include <utility>

namespace {

	using howdy::native::ComparePrivilegeResult;
	using howdy::native::ComparePrivilegeStatus;
	using howdy::native::CompareSandboxProofTestAccess;
	using howdy::native::CompareSandboxResult;
	using howdy::native::CompareSandboxStatus;
	using howdy::native::TracingDisabledProof;
	using howdy::native::compare_privileges_internal::PrivilegeTransition;
	using howdy::native::compare_privileges_internal::PrivilegeTransitionOperations;
	using howdy::test::Expect;

	template <typename Proof>
	constexpr bool kPrivatelyIssuedProof =
	    !std::is_default_constructible_v<Proof> && !std::is_copy_constructible_v<Proof> &&
	    !std::is_trivially_copyable_v<Proof> && std::is_move_constructible_v<Proof>;

	static_assert(kPrivatelyIssuedProof<TracingDisabledProof>);
	static_assert(kPrivatelyIssuedProof<howdy::native::SandboxLimitsProof>);
	static_assert(kPrivatelyIssuedProof<howdy::native::DroppedPrivilegesProof>);
	static_assert(kPrivatelyIssuedProof<howdy::native::LockedDownProof>);

	struct TransitionContext {
		ComparePrivilegeStatus drop_status    = ComparePrivilegeStatus::kOk;
		CompareSandboxStatus   tracing_status = CompareSandboxStatus::kOk;
		int                    calls          = 0;
	};

	auto Drop(void *context) -> ComparePrivilegeResult {
		auto &state = *static_cast<TransitionContext *>(context);
		++state.calls;
		return {.status = state.drop_status, .error_message = {}};
	}

	auto Recheck(void *context) -> std::expected<TracingDisabledProof, CompareSandboxResult> {
		auto &state = *static_cast<TransitionContext *>(context);
		if (state.calls++ == 1 && state.tracing_status == CompareSandboxStatus::kOk) {
			return CompareSandboxProofTestAccess::ForgeForTest();
		}
		return std::unexpected(CompareSandboxResult{.status = state.tracing_status});
	}

	auto TestProofTransition() -> bool {
		const auto cases = std::to_array<TransitionContext>({
		    {},
		    {.drop_status = ComparePrivilegeStatus::kLookupFailed},
		    {.drop_status = ComparePrivilegeStatus::kInvalidIdentity},
		    {.drop_status = ComparePrivilegeStatus::kCapabilityFailure},
		    {.drop_status = ComparePrivilegeStatus::kVerificationFailure},
		    {.tracing_status = CompareSandboxStatus::kDumpableFailure},
		    {.tracing_status = CompareSandboxStatus::kTracerInspectionFailure},
		    {.tracing_status = CompareSandboxStatus::kTracerAttached},
		});
		bool       ok    = true;
		for (auto state : cases) {
			const PrivilegeTransitionOperations operations{
			    .context         = &state,
			    .drop            = Drop,
			    .recheck_tracing = Recheck,
			};
			auto       limits = CompareSandboxProofTestAccess::ForgeLimitsForTest();
			const auto apply  = [&] -> std::expected<howdy::native::DroppedPrivilegesProof,
			                                         howdy::native::ComparePrivilegeError> {
				return PrivilegeTransition::Run(std::move(limits), operations);
			};
			const auto result   = apply();
			const bool dropped  = state.drop_status == ComparePrivilegeStatus::kOk;
			const bool untraced = state.tracing_status == CompareSandboxStatus::kOk;
			ok &=
			    Expect(state.calls == (dropped ? 2 : 1), "check tracing after credential success");
			ok &= Expect(result.has_value() == (dropped && untraced),
			             "issue proof only after both checks");
			if (!result && !dropped) {
				ok &= Expect(result.error().result.status == state.drop_status &&
				                 !result.error().tracing_failure,
				             "preserve credential failure");
			} else if (!result && !untraced) {
				ok &= Expect(result.error().tracing_failure &&
				                 result.error().tracing_failure->status == state.tracing_status,
				             "preserve post-drop tracing failure");
			}
			const int calls = state.calls;
			ok &= Expect(!apply() && state.calls == calls,
			             "consumed limits proof cannot repeat the transition");
		}
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = TestProofTransition();
	ok &= RunComparePrivilegesNonRootTests();
	ok &= RunComparePrivilegesPrivilegedTests();
	ok &= RunComparePrivilegesFatalTests();
	return ok ? 0 : 1;
}
