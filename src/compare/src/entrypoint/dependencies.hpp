#pragma once

#include "base/state_trace.hpp"
#include "capture_session.hpp"
#include "compare_privileges/hardening_proofs.hpp"
#include "compare_privileges/privileges.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "vision/face_inference.hpp"

#include <expected>

#include <sys/types.h>

namespace howdy::native {

	// Test seam for capture, inference, tracing hardening, and the privilege transition.
	struct CompareEntrypointDependencies {
		CompareCaptureDependencies capture;
		StateTraceSink             trace{};
		FaceInferenceOperations    inference;
		void                      *context = nullptr;
		std::expected<DroppedPrivilegesProof, ComparePrivilegeError> (*drop_privileges)(
		    void *, SandboxLimitsProof &&) = nullptr;
		bool (*warm_model)(void *)         = nullptr;
		std::expected<LockedDownProof, CompareSeccompResult> (*apply_seccomp)(
		    void *, DroppedPrivilegesProof &&) = nullptr;
		std::expected<TracingDisabledProof, CompareSandboxResult> (*disable_tracing)(void *) =
		    nullptr;
	};

	[[nodiscard]] auto
	RunCompareEntrypointWithDependencies(int argc, char **argv, uid_t trusted_owner_uid,
	                                     const CompareEntrypointDependencies &dependencies) -> int;

}  // namespace howdy::native
