#pragma once

#include "base/state_trace.hpp"

namespace howdy::pam::state {

	// Each authentication and child wait emits on the thread running that flow.
	[[nodiscard]] auto PamTraceSink() noexcept -> howdy::native::StateTraceSink &;

}  // namespace howdy::pam::state
