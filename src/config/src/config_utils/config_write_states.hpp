#pragma once

#include "base/state_table.hpp"
#include "base/state_trace.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace howdy::native::config_utils_internal {

	enum class ConfigWriteState : std::uint8_t {
		kBegin,
		kPathChecked,
		kWriteGuarded,
		kReadyToStage,
		kStaged,
		kWritten,
		kRefused,
		kAborted,
		kDurable,
		kDurabilityUncertain,
	};

	using ConfigWriteEdge = StateEdge<ConfigWriteState>;
	using enum ConfigWriteState;

	inline constexpr StateTable kConfigWriteStates(std::to_array<ConfigWriteEdge>({
	    {.from = kBegin, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kBegin, .to = kPathChecked},
	    {.from = kPathChecked, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kPathChecked, .to = kWriteGuarded},
	    {.from = kWriteGuarded, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kWriteGuarded, .to = kReadyToStage},
	    {.from = kReadyToStage, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kReadyToStage, .to = kStaged},
	    {.from = kStaged, .to = kAborted, .kind = StateEdgeKind::kRollback},
	    {.from = kStaged, .to = kWritten},
	    {.from = kWritten, .to = kAborted, .kind = StateEdgeKind::kRollback},
	    {.from = kWritten, .to = kDurable},
	    {.from = kWritten, .to = kDurabilityUncertain},
	}));

	[[nodiscard]] constexpr auto ConfigWriteStateName(ConfigWriteState state) -> std::string_view {
		switch (state) {
			case kBegin:
				return "Begin";
			case kPathChecked:
				return "PathChecked";
			case kWriteGuarded:
				return "WriteGuarded";
			case kReadyToStage:
				return "ReadyToStage";
			case kStaged:
				return "Staged";
			case kWritten:
				return "Written";
			case kRefused:
				return "Refused";
			case kAborted:
				return "Aborted";
			case kDurable:
				return "Durable";
			case kDurabilityUncertain:
				return "DurabilityUncertain";
		}
		return {};
	}

	[[nodiscard]] auto ConfigWriteTraceSink() noexcept -> StateTraceSink &;

	template <ConfigWriteState from, ConfigWriteState to> void TraceConfigWrite() {
		static_assert(kConfigWriteStates.Allows(from, to));
		RecordStateTransition(ConfigWriteTraceSink(), {
		                                                  .table = "config_write",
		                                                  .from  = ConfigWriteStateName(from),
		                                                  .to    = ConfigWriteStateName(to),
		                                              });
	}

}  // namespace howdy::native::config_utils_internal
