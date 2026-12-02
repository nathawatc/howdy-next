#include "support_testing/syscall_faults.hpp"

#include "support/syscall.hpp"
#include "syscalls/internal.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace howdy::native::support_testing {

	namespace {

		auto ThreadFiredSyscalls() noexcept -> std::array<bool, kAllSyscalls.size()> & {
			static thread_local std::array<bool, kAllSyscalls.size()> fired{};
			return fired;
		}

	}  // namespace

	struct ScopedSyscallFaults::State {
		std::vector<Fault>                   faults;
		std::vector<bool>                    fired;
		std::array<int, kAllSyscalls.size()> calls{};
		syscalls::Interceptor                interceptor;

		static auto Decide(void *context, Syscall call) -> syscalls::Decision {
			auto     &state = *static_cast<State *>(context);
			const int count = ++state.calls.at(static_cast<std::size_t>(call));
			for (std::size_t index = 0; index < state.faults.size(); ++index) {
				const Fault &fault = state.faults.at(index);
				if (fault.call != call || fault.nth != count || state.fired.at(index)) {
					continue;
				}
				state.fired.at(index)                                    = true;
				ThreadFiredSyscalls().at(static_cast<std::size_t>(call)) = true;
				return std::visit(
				    [](const auto &kind) -> syscalls::Decision {
					    using Kind = std::decay_t<decltype(kind)>;
					    if constexpr (std::is_same_v<Kind, ErrnoFault>) {
						    return {.error_number = kind.error_number};
					    } else if constexpr (std::is_same_v<Kind, ShortTransfer>) {
						    return {.transfer_limit = kind.max_bytes};
					    } else {
						    if (kind.before) {
							    kind.before();
						    }
						    return {};
					    }
				    },
				    fault.kind);
			}
			return {};
		}
	};

	ScopedSyscallFaults::ScopedSyscallFaults(std::vector<Fault> faults)
	    : state_(std::make_unique<State>()) {
		state_->fired       = std::vector<bool>(faults.size(), false);
		state_->faults      = std::move(faults);
		state_->interceptor = {.context = state_.get(), .decide = &State::Decide};
		syscalls::SetInterceptor(&state_->interceptor);
	}

	ScopedSyscallFaults::~ScopedSyscallFaults() {
		syscalls::SetInterceptor(nullptr);
	}

	auto ScopedSyscallFaults::Calls(Syscall call) const -> int {
		return state_->calls.at(static_cast<std::size_t>(call));
	}

	auto ScopedSyscallFaults::Fired() const -> std::size_t {
		std::size_t fired = 0;
		for (const bool value : state_->fired) {
			fired += value ? 1U : 0U;
		}
		return fired;
	}

	auto FiredSyscalls() noexcept -> const std::array<bool, kAllSyscalls.size()> & {
		return ThreadFiredSyscalls();
	}

}  // namespace howdy::native::support_testing
