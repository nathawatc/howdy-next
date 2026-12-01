#include "config_testing/config_write_trace.hpp"

#include "base/state_trace.hpp"
#include "config_utils/config_write_states.hpp"

#include <utility>

namespace howdy::native::config_testing {

	ScopedConfigWriteTrace::ScopedConfigWriteTrace(StateTraceSink sink) noexcept
	    : previous_(std::exchange(config_utils_internal::ConfigWriteTraceSink(), sink)) {}

	ScopedConfigWriteTrace::~ScopedConfigWriteTrace() {
		config_utils_internal::ConfigWriteTraceSink() = previous_;
	}

}  // namespace howdy::native::config_testing
