#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace howdy::native {

	enum class StateEdgeKind : std::uint8_t {
		kNormal,
		// Undoes a partial step after a failure.
		kRollback,
		// Ends in a state that refuses the operation.
		kFailClosed,
	};

	template <typename State> struct StateEdge {
		State         from;
		State         to;
		StateEdgeKind kind = StateEdgeKind::kNormal;
	};

	// The transitions a state machine may take, declared once as data so tests can check a run
	// against them (state_trace.hpp) and review can read them as a diagram (RenderMermaid).
	template <typename State, std::size_t edge_count> class StateTable {
	public:
		constexpr explicit StateTable(std::array<StateEdge<State>, edge_count> edges)
		    : edges_(edges) {}

		[[nodiscard]] constexpr auto Allows(State from, State to) const -> bool {
			return std::ranges::any_of(edges_, [from, to](const StateEdge<State> &edge) -> bool {
				return edge.from == from && edge.to == to;
			});
		}

		[[nodiscard]] constexpr auto Edges() const -> std::span<const StateEdge<State>> {
			return edges_;
		}

	private:
		std::array<StateEdge<State>, edge_count> edges_;
	};

	// A Mermaid stateDiagram of `table`; rollback and fail-closed edges are labelled.
	template <typename State, std::size_t edge_count, typename Name>
	[[nodiscard]] auto RenderMermaid(const StateTable<State, edge_count> &table, Name name)
	    -> std::string {
		std::string text = "stateDiagram-v2\n";
		for (const auto &edge : table.Edges()) {
			text += "    " + std::string(name(edge.from)) + " --> " + std::string(name(edge.to));
			if (edge.kind == StateEdgeKind::kRollback) {
				text += " : rollback";
			} else if (edge.kind == StateEdgeKind::kFailClosed) {
				text += " : fail closed";
			}
			text += '\n';
		}
		return text;
	}

}  // namespace howdy::native
