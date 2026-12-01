#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace howdy::native {

	// Every libc call support makes on a descriptor or path. Each goes through support's private
	// syscall table, the one place howdy_support_testing injects faults; the fault matrix
	// (src/support/tests/fault_matrix.tsv) has a row for each value and each fault it can take.
	enum class Syscall : std::uint8_t {
		kOpenat,
		kFstat,
		kFstatat,
		kFcntl,
		kRead,
		kPread,
		kWrite,
		kFsync,
		kRenameat,
		kRenameat2,
		kUnlinkat,
		kMkdirat,
		kMkostemp,
		kFchmod,
		kFchown,
		kFlock,
		kClose,
		kSetenv,
		kUnsetenv,
		kNoNewPrivileges,
		kInitgroups,
		kPipe2,
		kFork,
		kPosixSpawn,
		kWaitpid,
		kSyslog,
		kCount,
	};

	inline constexpr auto kAllSyscalls = std::to_array<Syscall>({
	    Syscall::kOpenat,     Syscall::kFstat,     Syscall::kFstatat,  Syscall::kFcntl,
	    Syscall::kRead,       Syscall::kPread,     Syscall::kWrite,    Syscall::kFsync,
	    Syscall::kRenameat,   Syscall::kRenameat2, Syscall::kUnlinkat, Syscall::kMkdirat,
	    Syscall::kMkostemp,   Syscall::kFchmod,    Syscall::kFchown,   Syscall::kFlock,
	    Syscall::kClose,      Syscall::kSetenv,    Syscall::kUnsetenv, Syscall::kNoNewPrivileges,
	    Syscall::kInitgroups, Syscall::kPipe2,     Syscall::kFork,     Syscall::kPosixSpawn,
	    Syscall::kWaitpid,    Syscall::kSyslog,
	});

	static_assert(kAllSyscalls.size() == static_cast<std::size_t>(Syscall::kCount));

	[[nodiscard]] constexpr auto SyscallName(Syscall call) -> std::string_view {
		switch (call) {
			case Syscall::kOpenat:
				return "openat";
			case Syscall::kFstat:
				return "fstat";
			case Syscall::kFstatat:
				return "fstatat";
			case Syscall::kFcntl:
				return "fcntl";
			case Syscall::kRead:
				return "read";
			case Syscall::kPread:
				return "pread";
			case Syscall::kWrite:
				return "write";
			case Syscall::kFsync:
				return "fsync";
			case Syscall::kRenameat:
				return "renameat";
			case Syscall::kRenameat2:
				return "renameat2";
			case Syscall::kUnlinkat:
				return "unlinkat";
			case Syscall::kMkdirat:
				return "mkdirat";
			case Syscall::kMkostemp:
				return "mkostemp";
			case Syscall::kFchmod:
				return "fchmod";
			case Syscall::kFchown:
				return "fchown";
			case Syscall::kFlock:
				return "flock";
			case Syscall::kClose:
				return "close";
			case Syscall::kSetenv:
				return "setenv";
			case Syscall::kUnsetenv:
				return "unsetenv";
			case Syscall::kNoNewPrivileges:
				return "prctl-no-new-privs";
			case Syscall::kInitgroups:
				return "initgroups";
			case Syscall::kPipe2:
				return "pipe2";
			case Syscall::kFork:
				return "fork";
			case Syscall::kPosixSpawn:
				return "posix_spawn";
			case Syscall::kWaitpid:
				return "waitpid";
			case Syscall::kSyslog:
				return "syslog";
			case Syscall::kCount:
				break;
		}
		return "unknown";
	}

}  // namespace howdy::native
