#pragma once

#include "base/state_table.hpp"
#include "base/state_trace.hpp"
#include "state_trace.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace howdy::pam::state {

	enum class ChildLifecycleState : std::uint8_t {
		kBegin,
		kTracked,
		kStopping,
		kReaped,
		kExternallyReaped,
		kRefused,
	};

	inline constexpr howdy::native::StateTable
	    kChildLifecycle(std::to_array<howdy::native::StateEdge<ChildLifecycleState>>({
	        {.from = ChildLifecycleState::kBegin, .to = ChildLifecycleState::kTracked},
	        {
	            .from = ChildLifecycleState::kBegin,
	            .to   = ChildLifecycleState::kRefused,
	            .kind = howdy::native::StateEdgeKind::kFailClosed,
	        },
	        {.from = ChildLifecycleState::kTracked, .to = ChildLifecycleState::kReaped},
	        {.from = ChildLifecycleState::kTracked, .to = ChildLifecycleState::kExternallyReaped},
	        {.from = ChildLifecycleState::kTracked, .to = ChildLifecycleState::kStopping},
	        {
	            .from = ChildLifecycleState::kTracked,
	            .to   = ChildLifecycleState::kRefused,
	            .kind = howdy::native::StateEdgeKind::kFailClosed,
	        },
	        {.from = ChildLifecycleState::kStopping, .to = ChildLifecycleState::kReaped},
	        {.from = ChildLifecycleState::kStopping, .to = ChildLifecycleState::kExternallyReaped},
	        {
	            .from = ChildLifecycleState::kStopping,
	            .to   = ChildLifecycleState::kRefused,
	            .kind = howdy::native::StateEdgeKind::kFailClosed,
	        },
	    }));

	[[nodiscard]] constexpr auto Name(ChildLifecycleState state) -> std::string_view {
		switch (state) {
			case ChildLifecycleState::kBegin:
				return "Begin";
			case ChildLifecycleState::kTracked:
				return "Tracked";
			case ChildLifecycleState::kStopping:
				return "Stopping";
			case ChildLifecycleState::kReaped:
				return "Reaped";
			case ChildLifecycleState::kExternallyReaped:
				return "ExternallyReaped";
			case ChildLifecycleState::kRefused:
				return "Refused";
		}
		return {};
	}

	template <ChildLifecycleState from, ChildLifecycleState to> void TraceChildLifecycle() {
		static_assert(kChildLifecycle.Allows(from, to));
		howdy::native::RecordStateTransition(PamTraceSink(), {
		                                                         .table = "pam_child_lifecycle",
		                                                         .from  = Name(from),
		                                                         .to    = Name(to),
		                                                     });
	}

}  // namespace howdy::pam::state
