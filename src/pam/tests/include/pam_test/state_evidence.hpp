#pragma once

#include "base/state_trace.hpp"
#include "state_trace.hpp"
#include "state_trace_test.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace howdy::test::pam_state {

	class ScopedEvidence final {
	public:
		explicit ScopedEvidence(std::string_view table)
		    : table_(table)
		    , previous_(std::exchange(pam::state::PamTraceSink(), {
		                                                              .context = this,
		                                                              .record  = Record,
		                                                          })) {}

		~ScopedEvidence() {
			pam::state::PamTraceSink() = previous_;
		}

		ScopedEvidence(const ScopedEvidence &)                     = delete;
		auto operator=(const ScopedEvidence &) -> ScopedEvidence & = delete;
		ScopedEvidence(ScopedEvidence &&)                          = delete;
		auto operator=(ScopedEvidence &&) -> ScopedEvidence &      = delete;

		template <typename Table, typename Name>
		[[nodiscard]] auto Verify(const Table &table, Name name,
		                          const std::filesystem::path &output) const -> bool {
			StateEvidence evidence;
			const auto    sink = evidence.Sink();
			std::span     remaining(transitions_);
			bool ok = Expect(!remaining.empty(), "the PAM test emits runtime state evidence");
			while (!remaining.empty()) {
				std::size_t count = 1;
				while (count < remaining.size() &&
				       remaining.subspan(count).front().from != "Begin") {
					++count;
				}
				const auto run = remaining.first(count);
				for (const auto &edge : run) {
					native::RecordStateTransition(sink, edge);
				}
				const auto terminal = run.back().to;
				const bool is_terminal =
				    std::ranges::none_of(table.Edges(), [&](const auto &edge) -> bool {
					    return name(edge.from) == terminal;
				    });
				ok &= Expect(is_terminal, "the traced PAM run reaches a terminal state");
				ok &= evidence.CheckRun(table, name,
				                        {
				                            .table    = table_,
				                            .entry    = "Begin",
				                            .terminal = terminal,
				                            .label    = "PAM state trace follows its table",
				                        });
				remaining = remaining.subspan(count);
			}
			return evidence.Finish(table, name, output) && ok;
		}

	private:
		static void Record(void *context, const native::StateTransition &edge) {
			auto &evidence = *static_cast<ScopedEvidence *>(context);
			if (edge.table == evidence.table_) {
				evidence.transitions_.push_back(edge);
			}
		}

		std::string_view                     table_;
		std::vector<native::StateTransition> transitions_;
		native::StateTraceSink               previous_;
	};

}  // namespace howdy::test::pam_state
