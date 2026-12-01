#pragma once

#include "base/state_table.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace howdy::native::auth_helper::command {

	enum class RequestState : std::uint8_t {
		kBegin,
		kCallerVerified,
		kAuthorized,
		kFilesOpened,
		kSent,
		kRefused,
	};

	using RequestEdge = StateEdge<RequestState>;
	using enum RequestState;

	inline constexpr StateTable kAuthHelperRequest(std::to_array<RequestEdge>({
	    {.from = kBegin, .to = kCallerVerified},
	    {.from = kBegin, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kCallerVerified, .to = kAuthorized},
	    {.from = kCallerVerified, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kAuthorized, .to = kFilesOpened},
	    {.from = kAuthorized, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kFilesOpened, .to = kSent},
	    {.from = kFilesOpened, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	}));

	[[nodiscard]] constexpr auto RequestStateName(RequestState state) -> std::string_view {
		switch (state) {
			case kBegin:
				return "Begin";
			case kCallerVerified:
				return "CallerVerified";
			case kAuthorized:
				return "Authorized";
			case kFilesOpened:
				return "FilesOpened";
			case kSent:
				return "Sent";
			case kRefused:
				return "Refused";
		}
		return {};
	}

}  // namespace howdy::native::auth_helper::command
