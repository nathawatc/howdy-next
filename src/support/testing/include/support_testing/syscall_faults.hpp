#pragma once

#include "support/syscall.hpp"

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <variant>
#include <vector>

// Deterministic failures for every call support makes through its syscall table. Link
// howdy_support_testing to use it; production binaries cannot (TESTING-LINK).
namespace howdy::native::support_testing {

	// The call fails with this errno.
	struct ErrnoFault {
		int error_number = 0;
	};

	// The call runs but moves at most this many bytes (read, pread, write).
	struct ShortTransfer {
		std::size_t max_bytes = 0;
	};

	// `before` runs, then the real call: the way to model a race (swap a path for a symlink,
	// replace a file, unlink it) at an exact point.
	struct Interpose {
		std::function<void()> before;
	};

	struct Fault {
		Syscall call = Syscall::kOpenat;
		// Which call of `call` inside the scope this fault takes, counting from 1.
		int                                                nth = 1;
		std::variant<ErrnoFault, ShortTransfer, Interpose> kind;
	};

	// Installs `faults` on the current thread for its lifetime. Scopes on one thread do not nest.
	class ScopedSyscallFaults {
	public:
		explicit ScopedSyscallFaults(std::vector<Fault> faults);
		ScopedSyscallFaults(const ScopedSyscallFaults &)                     = delete;
		auto operator=(const ScopedSyscallFaults &) -> ScopedSyscallFaults & = delete;
		ScopedSyscallFaults(ScopedSyscallFaults &&)                          = delete;
		auto operator=(ScopedSyscallFaults &&) -> ScopedSyscallFaults &      = delete;
		~ScopedSyscallFaults();

		// How many times `call` ran (or was failed) inside the scope.
		[[nodiscard]] auto Calls(Syscall call) const -> int;
		// How many of the faults took effect; a fault whose call never came stays unfired.
		[[nodiscard]] auto Fired() const -> std::size_t;

	private:
		struct State;
		std::unique_ptr<State> state_;
	};

	// Syscalls that have had at least one fault fire on the current thread.
	[[nodiscard]] auto FiredSyscalls() noexcept -> const std::array<bool, kAllSyscalls.size()> &;

}  // namespace howdy::native::support_testing
