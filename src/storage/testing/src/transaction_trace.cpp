#include "storage_testing/transaction_trace.hpp"

#include "base/state_trace.hpp"
#include "user_model_store/transaction_states.hpp"

#include <utility>

namespace howdy::native::user_model_store_testing {

	ScopedTransactionTrace::ScopedTransactionTrace(StateTraceSink sink) noexcept
	    : previous_(std::exchange(user_model_store_internal::TransactionTraceSink(), sink)) {}

	ScopedTransactionTrace::~ScopedTransactionTrace() {
		user_model_store_internal::TransactionTraceSink() = previous_;
	}

}  // namespace howdy::native::user_model_store_testing
