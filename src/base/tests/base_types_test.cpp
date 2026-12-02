#include "base/absolute_path.hpp"
#include "base/path_component.hpp"
#include "test_support.hpp"

#include <array>
#include <string>
#include <string_view>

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

}  // namespace

auto main() -> int {
	bool ok = true;
	ok &= TestAbsolutePath();
	ok &= TestPathComponent();
	return ok ? 0 : 1;
}
