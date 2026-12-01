#pragma once

#include "base/state_trace.hpp"

namespace howdy::native::config_testing {

	class ScopedConfigWriteTrace {
	public:
		explicit ScopedConfigWriteTrace(StateTraceSink sink) noexcept;
		ScopedConfigWriteTrace(const ScopedConfigWriteTrace &)                     = delete;
		auto operator=(const ScopedConfigWriteTrace &) -> ScopedConfigWriteTrace & = delete;
		ScopedConfigWriteTrace(ScopedConfigWriteTrace &&)                          = delete;
		auto operator=(ScopedConfigWriteTrace &&) -> ScopedConfigWriteTrace &      = delete;
		~ScopedConfigWriteTrace();

	private:
		StateTraceSink previous_;
	};

}  // namespace howdy::native::config_testing
