#pragma once

#include "base/strong_types.hpp"

#include <cstdint>
#include <expected>
#include <utility>

namespace howdy::native {

	enum class CompareSandboxStatus : std::uint8_t {
		kOk,
		kNoNewPrivilegesFailure,
		kDumpableFailure,
		kTracerInspectionFailure,
		kTracerAttached,
		kLimitInspectionFailure,
		kLimitBelowMinimum,
		kLimitApplicationFailure,
		kInvalidDependencies,
	};

	enum class CompareSandboxResource : std::uint8_t {
		kNone,
		kCpu,
		kOpenFiles,
		kCore,
		kAddressSpace,
	};

	struct CompareSandboxResult {
		CompareSandboxStatus   status       = CompareSandboxStatus::kOk;
		CompareSandboxResource resource     = CompareSandboxResource::kNone;
		int                    error_number = 0;
	};

	struct CompareSandboxProofTestAccess;

	class TracingDisabledProof final {
	public:
		~TracingDisabledProof()                                                = default;
		TracingDisabledProof(const TracingDisabledProof &)                     = delete;
		auto operator=(const TracingDisabledProof &) -> TracingDisabledProof & = delete;
		auto operator=(TracingDisabledProof &&) -> TracingDisabledProof &      = delete;

		TracingDisabledProof(TracingDisabledProof &&other) noexcept
		    : valid_(std::exchange(other.valid_, false)) {}

	private:
		TracingDisabledProof() = default;
		bool valid_            = true;

		friend struct CompareSandboxProofTestAccess;
		friend auto DisableCompareTracing()
		    -> std::expected<TracingDisabledProof, CompareSandboxResult>;
		friend auto ApplyCompareSandbox(const TracingDisabledProof &tracing, TimeoutSeconds timeout)
		    -> std::expected<class SandboxLimitsProof, CompareSandboxResult>;
	};

	class SandboxLimitsProof final {
	public:
		~SandboxLimitsProof()                                              = default;
		SandboxLimitsProof(const SandboxLimitsProof &)                     = delete;
		auto operator=(const SandboxLimitsProof &) -> SandboxLimitsProof & = delete;
		auto operator=(SandboxLimitsProof &&) -> SandboxLimitsProof &      = delete;

		SandboxLimitsProof(SandboxLimitsProof &&other) noexcept
		    : valid_(std::exchange(other.valid_, false)) {}

		[[nodiscard]] auto Valid() const noexcept -> bool {
			return valid_;
		}

		[[nodiscard]] auto Consume() && noexcept -> bool {
			return std::exchange(valid_, false);
		}

	private:
		SandboxLimitsProof() = default;
		bool valid_          = true;

		friend struct CompareSandboxProofTestAccess;
		friend auto ApplyCompareSandbox(const TracingDisabledProof &tracing, TimeoutSeconds timeout)
		    -> std::expected<SandboxLimitsProof, CompareSandboxResult>;
	};

	// Clear dumpability and refuse a tracer attached to any task.
	[[nodiscard]] auto DisableCompareTracing()
	    -> std::expected<TracingDisabledProof, CompareSandboxResult>;

	[[nodiscard]] auto ApplyCompareSandbox(const TracingDisabledProof &tracing,
	                                       TimeoutSeconds              timeout)
	    -> std::expected<SandboxLimitsProof, CompareSandboxResult>;

}  // namespace howdy::native
