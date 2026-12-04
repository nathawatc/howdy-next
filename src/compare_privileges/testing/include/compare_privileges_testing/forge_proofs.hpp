#pragma once

#include "compare_privileges/hardening_proofs.hpp"
#include "compare_privileges/privileges.hpp"

#include <expected>

namespace howdy::native {

	struct ComparePrivilegeProofTestAccess {
		[[nodiscard]] static auto ForgeForTest() -> DroppedPrivilegesProof {
			return {};
		}

		[[nodiscard]] static auto ForgeLockdownForTest() -> LockedDownProof {
			return LockedDownProof(CompareSeccompResult{});
		}

		[[nodiscard]] static auto ForgeLockdownForTest(CompareSeccompResult result)
		    -> std::expected<LockedDownProof, CompareSeccompResult> {
			switch (result.status) {
				case CompareSeccompStatus::kOk:
				case CompareSeccompStatus::kUnsupported:
				case CompareSeccompStatus::kUnsupportedArchitecture:
					return LockedDownProof(result);
				case CompareSeccompStatus::kFilterConstructionFailure:
				case CompareSeccompStatus::kInstallationFailure:
				case CompareSeccompStatus::kInvalidDependencies:
					break;
			}
			return std::unexpected(result);
		}
	};

}  // namespace howdy::native
