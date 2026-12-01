#pragma once

#include "base/state_trace.hpp"
#include "capture_session.hpp"
#include "compare_privileges/hardening_proofs.hpp"
#include "compare_privileges/privileges.hpp"
#include "compare_privileges_testing/forge_proofs.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "compare_sandbox_testing/forge_proofs.hpp"
#include "entrypoint/dependencies.hpp"
#include "vision/face_inference.hpp"

#include <cerrno>
#include <expected>
#include <optional>
#include <utility>

#include <sys/types.h>

namespace howdy::test::compare {

	using native::ComparePrivilegeError;
	using native::ComparePrivilegeProofTestAccess;
	using native::ComparePrivilegeResult;
	using native::CompareSandboxProofTestAccess;
	using native::CompareSandboxResource;
	using native::CompareSandboxResult;
	using native::CompareSandboxStatus;
	using native::CompareSeccompResult;
	using native::CompareSeccompStatus;
	using native::DroppedPrivilegesProof;
	using native::LockedDownProof;
	using native::SandboxLimitsProof;
	using native::TracingDisabledProof;

	struct CompareEntrypointTestHooks {
		native::CompareCaptureDependencies capture;
		native::StateTraceSink             trace{};
		native::FaceInferenceOperations    inference;
		void                              *context        = nullptr;
		ComparePrivilegeResult (*drop_privileges)(void *) = nullptr;
		bool (*warm_model)(void *)                        = nullptr;
		CompareSeccompResult (*apply_seccomp)(void *)     = nullptr;
		CompareSandboxResult (*disable_tracing)(void *)   = nullptr;
	};

	inline auto TestTracing(const CompareEntrypointTestHooks &hooks) -> CompareSandboxResult {
		if (hooks.disable_tracing == nullptr) {
			return {
			    .status       = CompareSandboxStatus::kInvalidDependencies,
			    .resource     = CompareSandboxResource::kNone,
			    .error_number = EINVAL,
			};
		}
		return hooks.disable_tracing(hooks.context);
	}

	inline auto RunCompareEntrypointWithHooks(int argc, char **argv, uid_t owner,
	                                          CompareEntrypointTestHooks hooks) -> int {
		return native::RunCompareEntrypointWithDependencies(
		    argc, argv, owner,
		    {
		        .capture         = hooks.capture,
		        .trace           = hooks.trace,
		        .inference       = hooks.inference,
		        .context         = &hooks,
		        .drop_privileges = [](void *context, SandboxLimitsProof &&limits)
		            -> std::expected<DroppedPrivilegesProof, ComparePrivilegeError> {
			        const auto &test = *static_cast<const CompareEntrypointTestHooks *>(context);
			        if (!std::move(limits).Consume() || test.drop_privileges == nullptr) {
				        return std::unexpected(ComparePrivilegeError{
				            .result =
				                {
				                    .error_message =
				                        "Injected compare privilege operation unavailable",
				                },
				            .tracing_failure = std::nullopt,
				        });
			        }
			        auto result = test.drop_privileges(test.context);
			        if (!native::ComparePrivilegeSucceeded(result)) {
				        return std::unexpected(ComparePrivilegeError{
				            .result          = std::move(result),
				            .tracing_failure = std::nullopt,
				        });
			        }
			        const auto tracing = TestTracing(test);
			        if (tracing.status != CompareSandboxStatus::kOk) {
				        return std::unexpected(ComparePrivilegeError{
				            .result =
				                {
				                    .error_message = "tracer check after credential change failed",
				                },
				            .tracing_failure = tracing,
				        });
			        }
			        return ComparePrivilegeProofTestAccess::ForgeForTest();
		        },
		        .warm_model = [](void *context) -> bool {
			        const auto &test = *static_cast<const CompareEntrypointTestHooks *>(context);
			        return test.warm_model == nullptr || test.warm_model(test.context);
		        },
		        .apply_seccomp = [](void *context, DroppedPrivilegesProof &&dropped)
		            -> std::expected<LockedDownProof, CompareSeccompResult> {
			        [[maybe_unused]] const auto consumed = std::move(dropped);
			        const auto &test = *static_cast<const CompareEntrypointTestHooks *>(context);
			        if (test.apply_seccomp == nullptr) {
				        return std::unexpected(CompareSeccompResult{
				            .status = CompareSeccompStatus::kInvalidDependencies,
				        });
			        }
			        return ComparePrivilegeProofTestAccess::ForgeLockdownForTest(
			            test.apply_seccomp(test.context));
		        },
		        .disable_tracing =
		            [](void *context) -> std::expected<TracingDisabledProof, CompareSandboxResult> {
			        const auto result =
			            TestTracing(*static_cast<const CompareEntrypointTestHooks *>(context));
			        if (result.status != CompareSandboxStatus::kOk) {
				        return std::unexpected(result);
			        }
			        return CompareSandboxProofTestAccess::ForgeForTest();
		        },
		    });
	}

}  // namespace howdy::test::compare
