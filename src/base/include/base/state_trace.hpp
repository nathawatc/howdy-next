#pragma once

#include <string_view>

namespace howdy::native {

	// One transition a state machine took, named by the machine's StateTable.
	struct StateTransition {
		std::string_view table;
		std::string_view from;
		std::string_view to;
	};

	// Where a state machine reports each transition it takes. Production passes the null sink;
	// tests record the run and check it against the machine's StateTable.
	struct StateTraceSink {
		void *context                                                    = nullptr;
		void (*record)(void *context, const StateTransition &transition) = nullptr;
	};

	inline void RecordStateTransition(const StateTraceSink  &sink,
	                                  const StateTransition &transition) {
		if (sink.record != nullptr) {
			sink.record(sink.context, transition);
		}
	}

}  // namespace howdy::native
