#pragma once

#include "base/state_trace.hpp"

namespace howdy::native::support_testing {

	class ScopedCommitTrace {
	public:
		explicit ScopedCommitTrace(StateTraceSink sink) noexcept;
		~ScopedCommitTrace();

		ScopedCommitTrace(const ScopedCommitTrace &)                     = delete;
		auto operator=(const ScopedCommitTrace &) -> ScopedCommitTrace & = delete;

		ScopedCommitTrace(ScopedCommitTrace &&)                     = delete;
		auto operator=(ScopedCommitTrace &&) -> ScopedCommitTrace & = delete;

	private:
		StateTraceSink previous_;
	};

}  // namespace howdy::native::support_testing
