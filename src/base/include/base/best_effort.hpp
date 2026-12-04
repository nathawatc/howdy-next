#pragma once

#include <cstdint>
#include <functional>
#include <utility>

namespace howdy::native {

	// The outcome of an operation whose failure the caller tolerates: optional warm-up, a camera
	// property the device may reject, or cleanup on a path that must not throw. Naming the
	// outcome keeps every tolerated exception in one place instead of in empty catch blocks.
	enum class BestEffortStatus : std::uint8_t {
		kNotRun,
		kCompleted,
		kThrew,
	};

	// Runs `operation`; an `Exception` it throws becomes kThrew, anything else propagates.
	template <typename Exception, typename Operation>
	auto TryBestEffort(Operation &&operation) -> BestEffortStatus {
		try {
			std::invoke(std::forward<Operation>(operation));
		} catch (const Exception &) {
			return BestEffortStatus::kThrew;
		}
		return BestEffortStatus::kCompleted;
	}

	// TryBestEffort for any exception, for destructors and other paths that must not throw.
	template <typename Operation>
	auto TryBestEffortNoexcept(Operation &&operation) noexcept -> BestEffortStatus {
		try {
			std::invoke(std::forward<Operation>(operation));
		} catch (...) {
			return BestEffortStatus::kThrew;
		}
		return BestEffortStatus::kCompleted;
	}

}  // namespace howdy::native
