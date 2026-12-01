#pragma once

#include "base/state_table.hpp"
#include "base/state_trace.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace howdy::native::user_model_store_internal {

	enum class TransactionState : std::uint8_t {
		kBegin,
		kGuarded,
		kDecided,
		kWritePending,
		kStaged,
		kExchanged,
		kRemoving,
		kMovedAside,
		kRefused,
		kWriteAborted,
		kRestored,
		kDurable,
		kDurabilityUncertain,
		kStateUncertain,
	};

	using TransactionEdge = StateEdge<TransactionState>;
	using enum TransactionState;

	inline constexpr StateTable kTransactionStates(std::to_array<TransactionEdge>({
	    {.from = kBegin, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kBegin, .to = kGuarded},
	    {.from = kGuarded, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kGuarded, .to = kDecided},
	    {.from = kDecided, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kDecided, .to = kWritePending},
	    {.from = kDecided, .to = kRemoving},
	    {.from = kWritePending, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kWritePending, .to = kStaged},
	    {.from = kStaged, .to = kWriteAborted, .kind = StateEdgeKind::kRollback},
	    {.from = kStaged, .to = kExchanged},
	    {.from = kStaged, .to = kDurable},
	    {.from = kStaged, .to = kDurabilityUncertain},
	    {.from = kExchanged, .to = kRestored, .kind = StateEdgeKind::kRollback},
	    {.from = kExchanged, .to = kStateUncertain, .kind = StateEdgeKind::kFailClosed},
	    {.from = kExchanged, .to = kDurable},
	    {.from = kExchanged, .to = kDurabilityUncertain},
	    {.from = kRemoving, .to = kRefused, .kind = StateEdgeKind::kFailClosed},
	    {.from = kRemoving, .to = kMovedAside},
	    {.from = kMovedAside, .to = kRestored, .kind = StateEdgeKind::kRollback},
	    {.from = kMovedAside, .to = kStateUncertain, .kind = StateEdgeKind::kFailClosed},
	    {.from = kMovedAside, .to = kDurable},
	    {.from = kMovedAside, .to = kDurabilityUncertain},
	}));

	[[nodiscard]] constexpr auto TransactionStateName(TransactionState state) -> std::string_view {
		switch (state) {
			case kBegin:
				return "Begin";
			case kGuarded:
				return "Guarded";
			case kDecided:
				return "Decided";
			case kWritePending:
				return "WritePending";
			case kStaged:
				return "Staged";
			case kExchanged:
				return "Exchanged";
			case kRemoving:
				return "Removing";
			case kMovedAside:
				return "MovedAside";
			case kRefused:
				return "Refused";
			case kWriteAborted:
				return "WriteAborted";
			case kRestored:
				return "Restored";
			case kDurable:
				return "Durable";
			case kDurabilityUncertain:
				return "DurabilityUncertain";
			case kStateUncertain:
				return "StateUncertain";
		}
		return {};
	}

	[[nodiscard]] auto TransactionTraceSink() noexcept -> StateTraceSink &;

	template <TransactionState from, TransactionState to> void TraceTransaction() {
		static_assert(kTransactionStates.Allows(from, to));
		RecordStateTransition(TransactionTraceSink(), {
		                                                  .table = "storage_transaction",
		                                                  .from  = TransactionStateName(from),
		                                                  .to    = TransactionStateName(to),
		                                              });
	}

}  // namespace howdy::native::user_model_store_internal
