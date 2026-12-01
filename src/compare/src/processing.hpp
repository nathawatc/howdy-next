#pragma once

#include "base/state_trace.hpp"
#include "capture_session.hpp"
#include "compare_privileges/hardening_proofs.hpp"
#include "compare_privileges/privileges.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "protocol/compare_exit.hpp"

#include <expected>
#include <functional>
#include <variant>

namespace howdy::native::compare_processing_internal {

	using CompareProcessingResult =
	    std::variant<CompareCaptureOpenResult, ComparePrivilegeError, CompareExit>;

	using InitializeModelFn = bool (*)(void *context);
	using OpenCaptureFn     = CompareCaptureOpenResult (*)(void *context);
	using DropPrivilegesFn  = std::expected<DroppedPrivilegesProof, ComparePrivilegeError> (*)(
	    void *, SandboxLimitsProof &&);
	using ApplySeccompFn =
	    std::expected<LockedDownProof, CompareSeccompResult> (*)(void *, DroppedPrivilegesProof &&);
	using ConstructEngineFn = void (*)(void *, const LockedDownProof &);
	using ResetTimeoutFn    = void (*)(void *context);
	using WarmModelFn       = bool (*)(void *, const LockedDownProof &);
	using RunFrameLoopFn    = CompareExit (*)(void                  *context,
	                                          std::function<void()> &before_first_encode);

	struct CompareProcessingDependencies {
		void             *context          = nullptr;
		InitializeModelFn initialize_model = nullptr;
		StateTraceSink    trace{};
		OpenCaptureFn     open_capture     = nullptr;
		DropPrivilegesFn  drop_privileges  = nullptr;
		ApplySeccompFn    apply_seccomp    = nullptr;
		ConstructEngineFn construct_engine = nullptr;
		ResetTimeoutFn    reset_timeout    = nullptr;
		WarmModelFn       warm_model       = nullptr;
		RunFrameLoopFn    run_frame_loop   = nullptr;
	};

	[[nodiscard]] auto RunCompareProcessing(SandboxLimitsProof                 &&limits,
	                                        const CompareProcessingDependencies &dependencies)
	    -> CompareProcessingResult;

}  // namespace howdy::native::compare_processing_internal
