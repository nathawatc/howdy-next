// Prints the compare seccomp filter as a reviewable artifact: a per-syscall verdict summary and an
// annotated listing of every BPF instruction. native-compare-seccomp-allowlist compares the output
// with the committed golden for the build architecture, so any filter change is a reviewed diff.
#include "seccomp/internal.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <sys/syscall.h>

#include <linux/audit.h>
#include <linux/bpf_common.h>
#include <linux/filter.h>
#include <linux/seccomp.h>

namespace {

	using howdy::native::compare_privileges_internal::BuildCompareSeccompFilter;
	using howdy::native::compare_privileges_internal::kSeccompRetData;
	using howdy::native::compare_privileges_internal::kSeccompRetErrno;
	using howdy::native::compare_privileges_internal::kSeccompRetKillProcess;

	struct NamedValue {
		std::int64_t     number = 0;
		std::string_view name;
	};

	// Every syscall the filter may name; a number missing here stops the dump rather than
	// printing an anonymous entry a reviewer cannot check.
	auto SyscallNames() -> std::vector<NamedValue> {
		std::vector<NamedValue> names;
#ifdef SYS_read
		names.push_back({.number = SYS_read, .name = "read"});
#endif
#ifdef SYS_write
		names.push_back({.number = SYS_write, .name = "write"});
#endif
#ifdef SYS_writev
		names.push_back({.number = SYS_writev, .name = "writev"});
#endif
#ifdef SYS_close
		names.push_back({.number = SYS_close, .name = "close"});
#endif
#ifdef SYS_poll
		names.push_back({.number = SYS_poll, .name = "poll"});
#endif
#ifdef SYS_ppoll
		names.push_back({.number = SYS_ppoll, .name = "ppoll"});
#endif
#ifdef SYS_select
		names.push_back({.number = SYS_select, .name = "select"});
#endif
#ifdef SYS__newselect
		names.push_back({.number = SYS__newselect, .name = "_newselect"});
#endif
#ifdef SYS_pselect6
		names.push_back({.number = SYS_pselect6, .name = "pselect6"});
#endif
#ifdef SYS_fcntl
		names.push_back({.number = SYS_fcntl, .name = "fcntl"});
#endif
#ifdef SYS_lseek
		names.push_back({.number = SYS_lseek, .name = "lseek"});
#endif
#ifdef SYS_fstat
		names.push_back({.number = SYS_fstat, .name = "fstat"});
#endif
#ifdef SYS_newfstatat
		names.push_back({.number = SYS_newfstatat, .name = "newfstatat"});
#endif
#ifdef SYS_fstatat64
		names.push_back({.number = SYS_fstatat64, .name = "fstatat64"});
#endif
#ifdef SYS_mmap
		names.push_back({.number = SYS_mmap, .name = "mmap"});
#endif
#ifdef SYS_munmap
		names.push_back({.number = SYS_munmap, .name = "munmap"});
#endif
#ifdef SYS_mprotect
		names.push_back({.number = SYS_mprotect, .name = "mprotect"});
#endif
#ifdef SYS_madvise
		names.push_back({.number = SYS_madvise, .name = "madvise"});
#endif
#ifdef SYS_brk
		names.push_back({.number = SYS_brk, .name = "brk"});
#endif
#ifdef SYS_futex
		names.push_back({.number = SYS_futex, .name = "futex"});
#endif
#ifdef SYS_futex_waitv
		names.push_back({.number = SYS_futex_waitv, .name = "futex_waitv"});
#endif
#ifdef SYS_sched_yield
		names.push_back({.number = SYS_sched_yield, .name = "sched_yield"});
#endif
#ifdef SYS_sched_getaffinity
		names.push_back({.number = SYS_sched_getaffinity, .name = "sched_getaffinity"});
#endif
#ifdef SYS_nanosleep
		names.push_back({.number = SYS_nanosleep, .name = "nanosleep"});
#endif
#ifdef SYS_clock_nanosleep
		names.push_back({.number = SYS_clock_nanosleep, .name = "clock_nanosleep"});
#endif
#ifdef SYS_clock_gettime
		names.push_back({.number = SYS_clock_gettime, .name = "clock_gettime"});
#endif
#ifdef SYS_clock_gettime64
		names.push_back({.number = SYS_clock_gettime64, .name = "clock_gettime64"});
#endif
#ifdef SYS_gettimeofday
		names.push_back({.number = SYS_gettimeofday, .name = "gettimeofday"});
#endif
#ifdef SYS_getpid
		names.push_back({.number = SYS_getpid, .name = "getpid"});
#endif
#ifdef SYS_gettid
		names.push_back({.number = SYS_gettid, .name = "gettid"});
#endif
#ifdef SYS_getuid
		names.push_back({.number = SYS_getuid, .name = "getuid"});
#endif
#ifdef SYS_geteuid
		names.push_back({.number = SYS_geteuid, .name = "geteuid"});
#endif
#ifdef SYS_getgid
		names.push_back({.number = SYS_getgid, .name = "getgid"});
#endif
#ifdef SYS_getegid
		names.push_back({.number = SYS_getegid, .name = "getegid"});
#endif
#ifdef SYS_rt_sigaction
		names.push_back({.number = SYS_rt_sigaction, .name = "rt_sigaction"});
#endif
#ifdef SYS_rt_sigprocmask
		names.push_back({.number = SYS_rt_sigprocmask, .name = "rt_sigprocmask"});
#endif
#ifdef SYS_rt_sigreturn
		names.push_back({.number = SYS_rt_sigreturn, .name = "rt_sigreturn"});
#endif
#ifdef SYS_sigaltstack
		names.push_back({.number = SYS_sigaltstack, .name = "sigaltstack"});
#endif
#ifdef SYS_rseq
		names.push_back({.number = SYS_rseq, .name = "rseq"});
#endif
#ifdef SYS_set_robust_list
		names.push_back({.number = SYS_set_robust_list, .name = "set_robust_list"});
#endif
#ifdef SYS_getrandom
		names.push_back({.number = SYS_getrandom, .name = "getrandom"});
#endif
#ifdef SYS_exit
		names.push_back({.number = SYS_exit, .name = "exit"});
#endif
#ifdef SYS_exit_group
		names.push_back({.number = SYS_exit_group, .name = "exit_group"});
#endif
#ifdef SYS_restart_syscall
		names.push_back({.number = SYS_restart_syscall, .name = "restart_syscall"});
#endif
#ifdef SYS_openat
		names.push_back({.number = SYS_openat, .name = "openat"});
#endif
#ifdef SYS_open
		names.push_back({.number = SYS_open, .name = "open"});
#endif
#ifdef SYS_mremap
		names.push_back({.number = SYS_mremap, .name = "mremap"});
#endif
#ifdef SYS_ioctl
		names.push_back({.number = SYS_ioctl, .name = "ioctl"});
#endif
#ifdef SYS_prctl
		names.push_back({.number = SYS_prctl, .name = "prctl"});
#endif
#ifdef SYS_clone3
		names.push_back({.number = SYS_clone3, .name = "clone3"});
#endif
#ifdef SYS_clone
		names.push_back({.number = SYS_clone, .name = "clone"});
#endif
		return names;
	}

	auto ArchitectureNames() -> std::vector<NamedValue> {
		std::vector<NamedValue> names;
#ifdef AUDIT_ARCH_X86_64
		names.push_back({.number = AUDIT_ARCH_X86_64, .name = "AUDIT_ARCH_X86_64"});
#endif
#ifdef AUDIT_ARCH_AARCH64
		names.push_back({.number = AUDIT_ARCH_AARCH64, .name = "AUDIT_ARCH_AARCH64"});
#endif
#ifdef AUDIT_ARCH_RISCV64
		names.push_back({.number = AUDIT_ARCH_RISCV64, .name = "AUDIT_ARCH_RISCV64"});
#endif
		return names;
	}

	auto ErrnoNames() -> std::vector<NamedValue> {
		return {
		    {.number = EACCES, .name = "EACCES"},
		    {.number = ENOMEM, .name = "ENOMEM"},
		    {.number = ENOSYS, .name = "ENOSYS"},
		    {.number = EPERM, .name = "EPERM"},
		};
	}

	auto FindName(const std::vector<NamedValue> &names, std::int64_t number)
	    -> std::optional<std::string_view> {
		const auto found = std::ranges::find(names, number, &NamedValue::number);
		if (found == names.end()) {
			return std::nullopt;
		}
		return found->name;
	}

	[[noreturn]] void Fail(std::size_t index, std::string_view what) {
		throw std::runtime_error(std::format("instruction {}: {}", index, what));
	}

	// What the accumulator holds on entry to an instruction, merged over every path reaching it.
	enum class AccumulatorKind : std::uint8_t {
		kUnreached,
		kUnknown,
		kArch,
		kNr,
		kArgumentLow,
		kMasked,
		kConflict,
	};

	struct Accumulator {
		AccumulatorKind kind     = AccumulatorKind::kUnreached;
		std::size_t     argument = 0;
	};

	auto SameAccumulator(Accumulator left, Accumulator right) -> bool {
		return left.kind == right.kind && left.argument == right.argument;
	}

	auto Merge(Accumulator current, Accumulator incoming) -> Accumulator {
		if (current.kind == AccumulatorKind::kUnreached || SameAccumulator(current, incoming)) {
			return incoming;
		}
		return {.kind = AccumulatorKind::kConflict};
	}

	constexpr std::size_t kArgumentCount = 6;

	auto LoadedField(__u32 offset) -> std::optional<Accumulator> {
		if (offset == offsetof(struct seccomp_data, nr)) {
			return Accumulator{.kind = AccumulatorKind::kNr};
		}
		if (offset == offsetof(struct seccomp_data, arch)) {
			return Accumulator{.kind = AccumulatorKind::kArch};
		}
		for (std::size_t argument = 0; argument < kArgumentCount; ++argument) {
			// The filter loads the low word of each argument; it only builds for little-endian.
			if (offset == offsetof(struct seccomp_data, args) + (argument * sizeof(__u64))) {
				return Accumulator{.kind = AccumulatorKind::kArgumentLow, .argument = argument};
			}
		}
		return std::nullopt;
	}

	auto FieldName(Accumulator field) -> std::string {
		switch (field.kind) {
			case AccumulatorKind::kNr:
				return "nr";
			case AccumulatorKind::kArch:
				return "arch";
			case AccumulatorKind::kArgumentLow:
				return std::format("args[{}].lo", field.argument);
			case AccumulatorKind::kMasked:
				return "masked";
			default:
				return "?";
		}
	}

	auto Action(std::size_t index, __u32 value) -> std::string {
		if (value == SECCOMP_RET_ALLOW) {
			return "ALLOW";
		}
		if (value == kSeccompRetKillProcess) {
			return "KILL_PROCESS";
		}
		if ((value & ~kSeccompRetData) == kSeccompRetErrno) {
			const auto name =
			    FindName(ErrnoNames(), static_cast<std::int64_t>(value & kSeccompRetData));
			if (!name) {
				Fail(index, std::format("unnamed errno {}; add it to ErrnoNames()",
				                        value & kSeccompRetData));
			}
			return std::format("ERRNO({})", *name);
		}
		Fail(index, std::format("unknown return action {:#010x}", value));
	}

	auto Operand(std::size_t index, Accumulator accumulator, __u32 value) -> std::string {
		if (accumulator.kind == AccumulatorKind::kNr) {
			const auto name = FindName(SyscallNames(), static_cast<std::int64_t>(value));
			if (!name) {
				Fail(index, std::format("unnamed syscall {}; add it to SyscallNames()", value));
			}
			return std::string(*name);
		}
		if (accumulator.kind == AccumulatorKind::kArch) {
			const auto name = FindName(ArchitectureNames(), static_cast<std::int64_t>(value));
			if (!name) {
				Fail(index, std::format("unnamed architecture {:#010x}", value));
			}
			return std::string(*name);
		}
		return std::format("{:#010x}", value);
	}

	struct Listing {
		std::vector<std::string> summary;
		std::vector<std::string> instructions;
	};

	constexpr auto kOpLoadWord  = static_cast<unsigned int>(BPF_LD | BPF_W | BPF_ABS);
	constexpr auto kOpAnd       = static_cast<unsigned int>(BPF_ALU | BPF_AND | BPF_K);
	constexpr auto kOpJumpEqual = static_cast<unsigned int>(BPF_JMP | BPF_JEQ | BPF_K);
	constexpr auto kOpJumpSet   = static_cast<unsigned int>(BPF_JMP | BPF_JSET | BPF_K);
	constexpr auto kOpReturn    = static_cast<unsigned int>(BPF_RET | BPF_K);

	class Disassembler {
	public:
		explicit Disassembler(std::vector<struct sock_filter> filter)
		    : filter_(std::move(filter))
		    , state_(filter_.size()) {
			if (!state_.empty()) {
				state_.front().kind = AccumulatorKind::kUnknown;
			}
		}

		auto Run() -> Listing {
			for (std::size_t index = 0; index < filter_.size(); ++index) {
				listing_.instructions.push_back(Decode(index));
			}
			std::ranges::sort(listing_.summary);
			return listing_;
		}

	private:
		// cBPF only jumps forward, so every predecessor's state is merged before it is read.
		void Flow(std::size_t from, std::size_t offset, Accumulator out) {
			const std::size_t target = from + 1 + offset;
			if (target >= filter_.size()) {
				Fail(from, "jump past the end of the filter");
			}
			state_.at(target) = Merge(state_.at(target), out);
		}

		auto Jump(std::size_t index, const struct sock_filter &instruction, Accumulator in)
		    -> std::string {
			const bool        equal   = instruction.code == kOpJumpEqual;
			const std::string operand = Operand(index, in, instruction.k);
			Flow(index, instruction.jt, in);
			Flow(index, instruction.jf, in);
			if (equal && in.kind == AccumulatorKind::kNr) {
				const std::size_t target = index + 1 + instruction.jt;
				const auto        taken  = filter_.at(target);
				const std::string verdict =
				    taken.code == kOpReturn ? Action(target, taken.k) : "CONDITIONAL";
				listing_.summary.push_back(std::format("{} {}", operand, verdict));
			}
			return std::format("{} {} {} +{} +{}", equal ? "jeq" : "jset", FieldName(in), operand,
			                   instruction.jt, instruction.jf);
		}

		auto Decode(std::size_t index) -> std::string {
			const struct sock_filter instruction = filter_.at(index);
			const Accumulator        in          = state_.at(index);
			if (in.kind == AccumulatorKind::kUnreached) {
				Fail(index, "unreachable instruction");
			}
			const unsigned int code = instruction.code;
			if (code == kOpLoadWord) {
				const auto field = LoadedField(instruction.k);
				if (!field) {
					Fail(index, std::format("load from unknown offset {}", instruction.k));
				}
				Flow(index, 0, *field);
				return std::format("ld {}", FieldName(*field));
			}
			if (code == kOpAnd) {
				Flow(index, 0, {.kind = AccumulatorKind::kMasked});
				return std::format("and {:#010x}", instruction.k);
			}
			if (code == kOpJumpEqual || code == kOpJumpSet) {
				return Jump(index, instruction, in);
			}
			if (code == kOpReturn) {
				return std::format("ret {}", Action(index, instruction.k));
			}
			Fail(index, std::format("unsupported opcode {:#06x}", code));
		}

		std::vector<struct sock_filter> filter_;
		std::vector<Accumulator>        state_;
		Listing                         listing_;
	};

	auto Run() -> int {
		const auto filter = BuildCompareSeccompFilter();
		if (filter.empty()) {
			std::cout << "# compare seccomp filter: none (unsupported architecture)\n";
			return 0;
		}
		const struct sock_filter last = filter.back();
		if (last.code != kOpReturn) {
			Fail(filter.size() - 1, "filter does not end in a return");
		}
		const Listing listing = Disassembler(filter).Run();
		std::cout << std::format("# compare seccomp filter: {} instructions\n", filter.size());
		std::cout << "## verdict per syscall (default: " << Action(filter.size() - 1, last.k)
		          << ")\n";
		for (const std::string &line : listing.summary) {
			std::cout << line << '\n';
		}
		std::cout << "## instructions (jump offsets are relative to the next instruction)\n";
		for (const std::string &line : listing.instructions) {
			std::cout << line << '\n';
		}
		return 0;
	}

}  // namespace

auto main() -> int {
	try {
		return Run();
	} catch (const std::exception &error) {
		std::cerr << "seccomp_allowlist_dump: " << error.what() << '\n';
	}
	return 1;
}
