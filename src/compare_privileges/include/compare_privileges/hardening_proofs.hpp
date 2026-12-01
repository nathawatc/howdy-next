#pragma once

#include <cstdint>
#include <expected>

namespace howdy::native {

	enum class CompareSeccompStatus : std::uint8_t {
		kOk,
		// Kernel lacks seccomp or seccomp filter mode.
		kUnsupported,
		// This build has no filter (target architecture or headers); the kernel may support it.
		kUnsupportedArchitecture,
		kFilterConstructionFailure,
		kInstallationFailure,
		kInvalidDependencies,
	};

	struct CompareSeccompResult {
		CompareSeccompStatus status       = CompareSeccompStatus::kOk;
		int                  error_number = 0;
	};

	[[nodiscard]] auto ApplyCompareSeccompFilter() -> CompareSeccompResult;

	class DroppedPrivilegesProof;
	struct ComparePrivilegeProofTestAccess;

	class LockedDownProof final {
	public:
		~LockedDownProof()                                           = default;
		LockedDownProof(const LockedDownProof &)                     = delete;
		auto operator=(const LockedDownProof &) -> LockedDownProof & = delete;
		auto operator=(LockedDownProof &&) -> LockedDownProof &      = delete;

		LockedDownProof(LockedDownProof &&other) noexcept
		    : result_(other.result_) {}

		[[nodiscard]] auto Result() const noexcept -> const CompareSeccompResult & {
			return result_;
		}

	private:
		explicit LockedDownProof(CompareSeccompResult result) noexcept
		    : result_(result) {}

		CompareSeccompResult result_;

		friend struct ComparePrivilegeProofTestAccess;
		friend auto InstallCompareSeccomp(DroppedPrivilegesProof &&dropped)
		    -> std::expected<LockedDownProof, CompareSeccompResult>;
	};

	[[nodiscard]] auto InstallCompareSeccomp(DroppedPrivilegesProof &&dropped)
	    -> std::expected<LockedDownProof, CompareSeccompResult>;

}  // namespace howdy::native
