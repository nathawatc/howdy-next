#pragma once

#include "base/state_trace.hpp"

namespace howdy::native::user_model_store_testing {

	class ScopedTransactionTrace {
	public:
		explicit ScopedTransactionTrace(StateTraceSink sink) noexcept;
		ScopedTransactionTrace(const ScopedTransactionTrace &)                     = delete;
		auto operator=(const ScopedTransactionTrace &) -> ScopedTransactionTrace & = delete;
		ScopedTransactionTrace(ScopedTransactionTrace &&)                          = delete;
		auto operator=(ScopedTransactionTrace &&) -> ScopedTransactionTrace &      = delete;
		~ScopedTransactionTrace();

	private:
		StateTraceSink previous_;
	};

}  // namespace howdy::native::user_model_store_testing
