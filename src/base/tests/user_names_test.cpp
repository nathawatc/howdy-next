#include "base/user_names.hpp"
#include "test_support.hpp"

#include <array>
#include <string>
#include <string_view>

auto main() -> int {
	using howdy::native::IsValidModelUserName;
	using howdy::native::ModelUserName;
	using howdy::test::Expect;

	bool       ok         = true;
	const auto max_length = std::string(howdy::native::kMaxModelUserNameBytes, 'a');
	const auto too_long   = max_length + 'a';

	struct NameCase {
		std::string_view user;
		bool             valid;
	};

	const auto cases = std::to_array<NameCase>({
	    {.user = "alice", .valid = true},
	    {.user = "alice@example.com", .valid = true},
	    {.user = max_length, .valid = true},
	    {.user = "", .valid = false},
	    {.user = "alice/bob", .valid = false},
	    {.user = "alice\\bob", .valid = false},
	    {.user = "../alice", .valid = false},
	    {.user = "alice..bob", .valid = false},
	    {.user = ".alice", .valid = false},
	    {.user = "-h", .valid = false},
	    {.user = "--help", .valid = false},
	    {.user = "alice bob", .valid = false},
	    {.user = too_long, .valid = false},
	    {.user = "a\001b", .valid = false},
	    {.user = std::string_view("a\0b", 3), .valid = false},
	    {.user = "alice\nbob", .valid = false},
	    {.user = ".", .valid = false},
	    {.user = "..", .valid = false},
	});

	for (const auto &test : cases) {
		const auto name = ModelUserName::Parse(test.user);
		ok &= Expect(IsValidModelUserName(test.user) == test.valid, test.user);
		ok &= Expect(name.has_value() == test.valid, test.user);
		if (name) {
			ok &= Expect(name->Get() == test.user, "a parsed name preserves its spelling");
		}
	}
	return ok ? 0 : 1;
}
