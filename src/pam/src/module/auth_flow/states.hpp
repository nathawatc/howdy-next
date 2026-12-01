#pragma once

#include "base/state_table.hpp"
#include "base/state_trace.hpp"
#include "state_trace.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace howdy::pam::state {

	enum class AuthFlowState : std::uint8_t {
		kBegin,
		kUserKnown,
		kRuntimeReady,
		kEligible,
		kPromptReady,
		kSkipped,
		kComplete,
		kRefused,
	};

	inline constexpr howdy::native::StateTable
	    kAuthFlow(std::to_array<howdy::native::StateEdge<AuthFlowState>>({
	        {.from = AuthFlowState::kBegin, .to = AuthFlowState::kUserKnown},
	        {
	            .from = AuthFlowState::kBegin,
	            .to   = AuthFlowState::kRefused,
	            .kind = howdy::native::StateEdgeKind::kFailClosed,
	        },
	        {.from = AuthFlowState::kUserKnown, .to = AuthFlowState::kRuntimeReady},
	        {
	            .from = AuthFlowState::kUserKnown,
	            .to   = AuthFlowState::kRefused,
	            .kind = howdy::native::StateEdgeKind::kFailClosed,
	        },
	        {.from = AuthFlowState::kRuntimeReady, .to = AuthFlowState::kEligible},
	        {.from = AuthFlowState::kRuntimeReady, .to = AuthFlowState::kSkipped},
	        {.from = AuthFlowState::kEligible, .to = AuthFlowState::kPromptReady},
	        {
	            .from = AuthFlowState::kEligible,
	            .to   = AuthFlowState::kRefused,
	            .kind = howdy::native::StateEdgeKind::kFailClosed,
	        },
	        {.from = AuthFlowState::kPromptReady, .to = AuthFlowState::kComplete},
	        {
	            .from = AuthFlowState::kPromptReady,
	            .to   = AuthFlowState::kRefused,
	            .kind = howdy::native::StateEdgeKind::kFailClosed,
	        },
	    }));

	[[nodiscard]] constexpr auto Name(AuthFlowState state) -> std::string_view {
		switch (state) {
			case AuthFlowState::kBegin:
				return "Begin";
			case AuthFlowState::kUserKnown:
				return "UserKnown";
			case AuthFlowState::kRuntimeReady:
				return "RuntimeReady";
			case AuthFlowState::kEligible:
				return "Eligible";
			case AuthFlowState::kPromptReady:
				return "PromptReady";
			case AuthFlowState::kSkipped:
				return "Skipped";
			case AuthFlowState::kComplete:
				return "Complete";
			case AuthFlowState::kRefused:
				return "Refused";
		}
		return {};
	}

	template <AuthFlowState from, AuthFlowState to> void TraceAuthFlow() {
		static_assert(kAuthFlow.Allows(from, to));
		howdy::native::RecordStateTransition(PamTraceSink(), {
		                                                         .table = "pam_auth_flow",
		                                                         .from  = Name(from),
		                                                         .to    = Name(to),
		                                                     });
	}

}  // namespace howdy::pam::state
