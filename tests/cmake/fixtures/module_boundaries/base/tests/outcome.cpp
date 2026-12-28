// A numeric fixture or a quoted return 77 is not a skip.
constexpr int kFixture = 77;
auto Check() -> int {
	return howdy::test::Skip("missing runtime prerequisite").exit_code;
}
