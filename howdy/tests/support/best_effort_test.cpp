#include "support/best_effort.hpp"
#include "support/strong_types.hpp"
#include "test_support.hpp"

#include <exception>
#include <stdexcept>
#include <type_traits>

namespace {

	using howdy::native::BestEffortStatus;
	using howdy::native::ErrorNumber;
	using howdy::native::TryBestEffort;
	using howdy::native::TryBestEffortNoexcept;
	using howdy::test::Expect;

	// A raw int must not stand in for an ErrorNumber, nor convert back without Get().
	static_assert(!std::is_convertible_v<int, ErrorNumber>);
	static_assert(!std::is_convertible_v<ErrorNumber, int>);
	static_assert(ErrorNumber(5) == ErrorNumber(5) && ErrorNumber(5) != ErrorNumber(6));
	static_assert(ErrorNumber(7).Get() == 7);

	auto TestTryBestEffort() -> bool {
		bool ok  = true;
		int  ran = 0;
		ok &= Expect(TryBestEffort<std::runtime_error>([&ran] -> void {
			             ++ran;
		             }) == BestEffortStatus::kCompleted &&
		                 ran == 1,
		             "a completed operation reports kCompleted");
		ok &= Expect(TryBestEffort<std::exception>([] -> void {
			             throw std::runtime_error("rejected");
		             }) == BestEffortStatus::kThrew,
		             "the tolerated exception type, or a base of it, reports kThrew");
		bool propagated = false;
		try {
			(void)TryBestEffort<std::runtime_error>([] -> void {
				throw std::logic_error("not tolerated");
			});
		} catch (const std::logic_error &) {
			propagated = true;
		}
		ok &= Expect(propagated, "exceptions outside the tolerated type propagate");
		return ok;
	}

	auto TestTryBestEffortNoexcept() -> bool {
		bool ok = true;
		static_assert(noexcept(TryBestEffortNoexcept([] -> void {
			howdy::test::ThrowNonStandardExceptionForTest();
		})));
		ok &= Expect(TryBestEffortNoexcept([] -> void {}) == BestEffortStatus::kCompleted,
		             "a completed cleanup reports kCompleted");
		ok &= Expect(TryBestEffortNoexcept([] -> void {
			             howdy::test::ThrowNonStandardExceptionForTest();
		             }) == BestEffortStatus::kThrew,
		             "a non-standard exception from cleanup reports kThrew instead of escaping");
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = true;
	ok &= TestTryBestEffort();
	ok &= TestTryBestEffortNoexcept();
	return ok ? 0 : 1;
}
