#pragma once

#include "base/state_table.hpp"
#include "base/state_trace.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace howdy::native::compare_entrypoint_private {

	enum class HardeningState : std::uint8_t {
		kBegin,
		kTracingDisabled,
		kLimitsApplied,
		kCredentialsDropped,
		kLockedDown,
		kEngineReady,
		kRefused,
	};

	using HardeningEdge = StateEdge<HardeningState>;
	using enum HardeningState;

	inline constexpr StateTable kCompareHardening(std::to_array<HardeningEdge>({
	    {.from = kBegin, .to = kTracingDisabled},
	    {.from = kBegin, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kTracingDisabled, .to = kLimitsApplied},
	    {.from = kTracingDisabled, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kLimitsApplied, .to = kCredentialsDropped},
	    {.from = kLimitsApplied, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kCredentialsDropped, .to = kLockedDown},
	    {.from = kCredentialsDropped, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kLockedDown, .to = kEngineReady},
	}));

	[[nodiscard]] constexpr auto HardeningStateName(HardeningState state) -> std::string_view {
		switch (state) {
			case kBegin:
				return "Begin";
			case kTracingDisabled:
				return "TracingDisabled";
			case kLimitsApplied:
				return "LimitsApplied";
			case kCredentialsDropped:
				return "CredentialsDropped";
			case kLockedDown:
				return "LockedDown";
			case kEngineReady:
				return "EngineReady";
			case kRefused:
				return "Refused";
		}
		return {};
	}

	template <HardeningState from, HardeningState to>
	void TraceHardening(const StateTraceSink &sink) {
		static_assert(kCompareHardening.Allows(from, to));
		RecordStateTransition(sink, {
		                                .table = "compare_hardening",
		                                .from  = HardeningStateName(from),
		                                .to    = HardeningStateName(to),
		                            });
	}

}  // namespace howdy::native::compare_entrypoint_private
