#pragma once

#include <concepts>

namespace howdy::native {

	// An integer with its own type, so two values that share a representation (a PID and an
	// errno, say) cannot be passed in each other's place. Construction is explicit; Get() is the
	// only way back to the raw value.
	template <typename Tag, std::integral Value> class StrongInt {
	public:
		constexpr explicit StrongInt(Value value) noexcept
		    : value_(value) {}

		[[nodiscard]] constexpr auto Get() const noexcept -> Value {
			return value_;
		}

		friend constexpr auto operator==(StrongInt, StrongInt) noexcept -> bool = default;

	private:
		Value value_;
	};

	struct ErrorNumberTag {};

	struct TimeoutSecondsTag {};

	// An errno value.
	using ErrorNumber    = StrongInt<ErrorNumberTag, int>;
	using TimeoutSeconds = StrongInt<TimeoutSecondsTag, int>;

}  // namespace howdy::native
