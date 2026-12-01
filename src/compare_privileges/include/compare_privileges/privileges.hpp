#pragma once

#include "compare_privileges/hardening_proofs.hpp"
#include "compare_sandbox/sandbox.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>

namespace howdy::native {

	enum class ComparePrivilegeStatus : std::uint8_t {
		kOk,
		kLookupFailed,
		kInvalidIdentity,
		kCapabilityFailure,
		kVerificationFailure,
	};

	struct ComparePrivilegeResult {
		ComparePrivilegeStatus status = ComparePrivilegeStatus::kVerificationFailure;
		std::string            error_message;
	};

	[[nodiscard]] constexpr auto
	ComparePrivilegeSucceeded(const ComparePrivilegeResult &result) noexcept -> bool {
		return result.status == ComparePrivilegeStatus::kOk;
	}

	[[nodiscard]] auto DropComparePrivileges() -> ComparePrivilegeResult;

	struct ComparePrivilegeError {
		ComparePrivilegeResult              result;
		std::optional<CompareSandboxResult> tracing_failure;
	};

	namespace compare_privileges_internal {
		struct PrivilegeTransition;
	}  // namespace compare_privileges_internal

	class DroppedPrivilegesProof final {
	public:
		~DroppedPrivilegesProof()                                                  = default;
		DroppedPrivilegesProof(const DroppedPrivilegesProof &)                     = delete;
		auto operator=(const DroppedPrivilegesProof &) -> DroppedPrivilegesProof & = delete;
		auto operator=(DroppedPrivilegesProof &&) -> DroppedPrivilegesProof &      = delete;

		DroppedPrivilegesProof(DroppedPrivilegesProof &&other) noexcept
		    : valid_(std::exchange(other.valid_, false)) {}

	private:
		DroppedPrivilegesProof() = default;
		bool valid_              = true;

		friend struct ComparePrivilegeProofTestAccess;
		friend struct compare_privileges_internal::PrivilegeTransition;
		friend auto InstallCompareSeccomp(DroppedPrivilegesProof &&dropped)
		    -> std::expected<LockedDownProof, CompareSeccompResult>;
	};

	[[nodiscard]] auto DropComparePrivileges(SandboxLimitsProof &&limits)
	    -> std::expected<DroppedPrivilegesProof, ComparePrivilegeError>;

}  // namespace howdy::native
