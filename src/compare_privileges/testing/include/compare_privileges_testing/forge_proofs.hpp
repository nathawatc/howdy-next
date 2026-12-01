#pragma once

#include "compare_privileges/hardening_proofs.hpp"
#include "compare_privileges/privileges.hpp"

namespace howdy::native {

	struct ComparePrivilegeProofTestAccess {
		[[nodiscard]] static auto ForgeForTest() -> DroppedPrivilegesProof {
			return {};
		}

		[[nodiscard]] static auto ForgeLockdownForTest() -> LockedDownProof {
			return LockedDownProof(CompareSeccompResult{});
		}
	};

}  // namespace howdy::native
