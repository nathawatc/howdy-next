#include "base/absolute_path.hpp"
#include "base/path_component.hpp"
#include "base/state_table.hpp"
#include "base/state_trace.hpp"
#include "test_support.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

	using howdy::native::AbsolutePath;
	using howdy::native::PathComponent;
	using howdy::test::Expect;
	using namespace std::string_view_literals;

	auto TestAbsolutePath() -> bool {
		struct Case {
			std::string_view text;
			bool             accepted;
		};

		bool       ok    = true;
		const auto cases = std::to_array<Case>({
		    {.text = "/", .accepted = true},
		    {.text = "/etc/howdy/config.ini", .accepted = true},
		    {.text = "", .accepted = false},
		    {.text = "etc/howdy", .accepted = false},
		    {.text = "//etc", .accepted = false},
		    {.text = "/etc//howdy", .accepted = false},
		    {.text = "/etc/howdy/", .accepted = false},
		    {.text = "/etc/./howdy", .accepted = false},
		    {.text = "/etc/../howdy", .accepted = false},
		    {.text = "/etc/howdy/..", .accepted = false},
		    {.text = "/etc/how\0dy"sv, .accepted = false},
		});
		for (const auto &test_case : cases) {
			ok &= Expect(AbsolutePath::Parse(test_case.text).has_value() == test_case.accepted,
			             std::string("AbsolutePath ") +
			                 (test_case.accepted ? "accepts " : "rejects ") +
			                 std::string(test_case.text));
		}
		const auto parsed = AbsolutePath::Parse("/var/lib/howdy");
		ok &= Expect(parsed && parsed->Path() == "/var/lib/howdy",
		             "AbsolutePath keeps the exact spelling");
		return ok;
	}

	auto TestPathComponent() -> bool {
		bool ok = true;
		for (const auto text : {""sv, "."sv, ".."sv, "a/b"sv, "/"sv, "a\0b"sv}) {
			ok &= Expect(!PathComponent::Parse(text).has_value(),
			             "PathComponent rejects a non-component");
		}
		for (const auto text : {"alice"sv, ".hidden"sv, "..."sv, "a b"sv}) {
			const auto component = PathComponent::Parse(text);
			ok &= Expect(component.has_value() && component->View() == text,
			             "PathComponent accepts a single entry name");
		}
		return ok;
	}

	enum class Door : std::uint8_t {
		kClosed,
		kOpen,
		kLocked,
	};

	constexpr auto DoorName(Door door) -> std::string_view {
		switch (door) {
			case Door::kClosed:
				return "Closed";
			case Door::kOpen:
				return "Open";
			case Door::kLocked:
				return "Locked";
		}
		return "Unknown";
	}

	using DoorEdge = howdy::native::StateEdge<Door>;

	constexpr howdy::native::StateTable<Door, 3> kDoorTable(std::to_array<DoorEdge>({
	    {.from = Door::kClosed, .to = Door::kOpen, .kind = howdy::native::StateEdgeKind::kNormal},
	    {.from = Door::kOpen, .to = Door::kClosed, .kind = howdy::native::StateEdgeKind::kRollback},
	    {
	        .from = Door::kClosed,
	        .to   = Door::kLocked,
	        .kind = howdy::native::StateEdgeKind::kFailClosed,
	    },
	}));

	static_assert(kDoorTable.Allows(Door::kClosed, Door::kOpen));
	static_assert(!kDoorTable.Allows(Door::kOpen, Door::kLocked));

	auto TestStateTable() -> bool {
		bool       ok      = true;
		const auto diagram = howdy::native::RenderMermaid(kDoorTable, DoorName);
		ok &= Expect(diagram == "stateDiagram-v2\n"
		                        "    Closed --> Open\n"
		                        "    Open --> Closed : rollback\n"
		                        "    Closed --> Locked : fail closed\n",
		             "RenderMermaid lists every edge with its kind");

		std::vector<std::string>            recorded;
		const howdy::native::StateTraceSink sink{
		    .context = &recorded,
		    .record  = [](void *context, const howdy::native::StateTransition &transition) -> void {
			    static_cast<std::vector<std::string> *>(context)->push_back(
			        std::string(transition.table) + ":" + std::string(transition.from) + "->" +
			        std::string(transition.to));
		    },
		};
		howdy::native::RecordStateTransition(sink,
		                                     {.table = "door", .from = "Closed", .to = "Open"});
		howdy::native::RecordStateTransition({}, {.table = "door", .from = "Open", .to = "Closed"});
		ok &= Expect(recorded == std::vector<std::string>{"door:Closed->Open"},
		             "a sink records transitions and the null sink drops them");
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = true;
	ok &= TestAbsolutePath();
	ok &= TestPathComponent();
	ok &= TestStateTable();
	return ok ? 0 : 1;
}
