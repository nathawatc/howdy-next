#include "support_testing/commit_trace.hpp"

#include "atomic_files/commit_states.hpp"
#include "base/state_trace.hpp"

namespace howdy::native::support_testing {

	ScopedCommitTrace::ScopedCommitTrace(StateTraceSink sink) noexcept
	    : previous_(atomic_files_detail::ExchangeCommitTrace(sink)) {}

	ScopedCommitTrace::~ScopedCommitTrace() {
		(void)atomic_files_detail::ExchangeCommitTrace(previous_);
	}

}  // namespace howdy::native::support_testing
