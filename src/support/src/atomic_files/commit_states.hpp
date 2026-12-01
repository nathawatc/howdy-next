#pragma once

#include "base/state_table.hpp"
#include "base/state_trace.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace howdy::native::atomic_files_detail {

	enum class CommitState : std::uint8_t {
		kStaged,
		kFileSynced,
		kFileClosed,
		kRenamed,
		kAborted,
		kDurable,
		kDurabilityUncertain,
	};

	using Edge = StateEdge<CommitState>;
	using enum CommitState;

	inline constexpr StateTable kCommitStates(std::to_array<Edge>({
	    {.from = kStaged, .to = kAborted, .kind = StateEdgeKind::kRollback},
	    {.from = kStaged, .to = kFileSynced},
	    {.from = kFileSynced, .to = kAborted, .kind = StateEdgeKind::kRollback},
	    {.from = kFileSynced, .to = kFileClosed},
	    {.from = kFileClosed, .to = kAborted, .kind = StateEdgeKind::kRollback},
	    {.from = kFileClosed, .to = kRenamed},
	    {.from = kRenamed, .to = kDurable},
	    {.from = kRenamed, .to = kDurabilityUncertain},
	}));

	[[nodiscard]] constexpr auto CommitStateName(CommitState state) -> std::string_view {
		switch (state) {
			case kStaged:
				return "Staged";
			case kFileSynced:
				return "FileSynced";
			case kFileClosed:
				return "FileClosed";
			case kRenamed:
				return "Renamed";
			case kAborted:
				return "Aborted";
			case kDurable:
				return "Durable";
			case kDurabilityUncertain:
				return "DurabilityUncertain";
		}
		return {};
	}

	[[nodiscard]] auto ExchangeCommitTrace(StateTraceSink sink) noexcept -> StateTraceSink;

	void RecordCommitTransition(CommitState from, CommitState to);

	template <CommitState from, CommitState to> void TraceCommit() {
		static_assert(kCommitStates.Allows(from, to));
		RecordCommitTransition(from, to);
	}

}  // namespace howdy::native::atomic_files_detail
