#include "state_trace.hpp"

#include "base/state_trace.hpp"

namespace howdy::pam::state {

	auto PamTraceSink() noexcept -> howdy::native::StateTraceSink & {
		constinit thread_local howdy::native::StateTraceSink sink;
		return sink;
	}

}  // namespace howdy::pam::state
