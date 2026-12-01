#pragma once

#include "base/state_table.hpp"
#include "base/state_trace.hpp"
#include "test_support.hpp"

#include <filesystem>
#include <fstream>
#include <span>
#include <string_view>
#include <vector>

namespace howdy::test {

	struct TraceRun {
		std::string_view table;
		std::string_view entry;
		std::string_view terminal;
		std::string_view label;
	};

	class StateEvidence {
	public:
		[[nodiscard]] auto Sink() -> native::StateTraceSink {
			return {
			    .context = this,
			    .record  = [](void *context, const native::StateTransition &edge) -> void {
				    static_cast<StateEvidence *>(context)->current_.push_back(edge);
			    },
			};
		}

		template <typename Table, typename Name>
		auto CheckRun(const Table &table, Name name, const TraceRun &run) -> bool {
			bool             ok       = Expect(!current_.empty(), run.label);
			std::string_view previous = run.entry;
			for (const auto &transition : current_) {
				ok &=
				    Expect(transition.table == run.table && previous == transition.from, run.label);
				previous     = transition.to;
				bool allowed = false;
				for (const auto &edge : table.Edges()) {
					allowed |= name(edge.from) == transition.from && name(edge.to) == transition.to;
				}
				ok &= Expect(allowed, run.label);
			}
			ok &= Expect(previous == run.terminal, run.label);
			all_.insert(all_.end(), current_.begin(), current_.end());
			current_.clear();
			return ok;
		}

		template <typename Table, typename Name>
		[[nodiscard]] auto Finish(const Table &table, Name name,
		                          const std::filesystem::path &output) const -> bool {
			bool ok = true;
			for (const auto &edge : table.Edges()) {
				if (edge.kind == native::StateEdgeKind::kNormal) {
					continue;
				}
				bool covered = false;
				for (const auto &transition : all_) {
					covered |= name(edge.from) == transition.from && name(edge.to) == transition.to;
				}
				ok &= Expect(covered, name(edge.from));
			}
			std::filesystem::create_directories(output.parent_path());
			std::ofstream trace(output);
			for (const auto &transition : all_) {
				trace << transition.table << '\t' << transition.from << '\t' << transition.to
				      << '\n';
			}
			trace.close();
			return Expect(trace.good(), "write state coverage trace") && ok;
		}

	private:
		std::vector<native::StateTransition> current_;
		std::vector<native::StateTransition> all_;
	};

}  // namespace howdy::test
