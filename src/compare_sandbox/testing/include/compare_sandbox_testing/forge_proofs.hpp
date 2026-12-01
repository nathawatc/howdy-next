#pragma once

#include "compare_sandbox/sandbox.hpp"

namespace howdy::native {

	struct CompareSandboxProofTestAccess {
		[[nodiscard]] static auto ForgeForTest() -> TracingDisabledProof {
			return {};
		}

		[[nodiscard]] static auto ForgeLimitsForTest() -> SandboxLimitsProof {
			return {};
		}
	};

}  // namespace howdy::native
