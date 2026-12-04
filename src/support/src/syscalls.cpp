#include "support/syscall.hpp"
#include "syscalls/internal.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>

#include <fcntl.h>
#include <grp.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <linux/prctl.h>

namespace howdy::native::syscalls {

	namespace {

		auto Renameat2Libc(int from_fd, const char *from, int to_fd, const char *to,
		                   unsigned int flags) -> int {
#ifdef SYS_renameat2
			return static_cast<int>(syscall(SYS_renameat2, from_fd, from, to_fd, to, flags));
#else
			(void)from_fd;
			(void)from;
			(void)to_fd;
			(void)to;
			(void)flags;
			errno = ENOSYS;
			return -1;
#endif
		}

		auto OpenatLibc(int directory_fd, const char *path, int flags, mode_t mode) -> int {
			return ::openat(directory_fd, path, flags, mode);
		}

		auto FcntlIntLibc(int fd, int command, int argument) -> int {
			return ::fcntl(fd, command, argument);
		}

		// The libc entry points, in one place.
		struct SyscallTable {
			int (*openat)(int, const char *, int, mode_t);
			int (*fstat)(int, struct stat *);
			int (*fstatat)(int, const char *, struct stat *, int);
			int (*fcntl_int)(int, int, int);
			ssize_t (*read)(int, void *, std::size_t);
			ssize_t (*pread)(int, void *, std::size_t, off_t);
			ssize_t (*write)(int, const void *, std::size_t);
			int (*fsync)(int);
			int (*renameat)(int, const char *, int, const char *);
			int (*renameat2)(int, const char *, int, const char *, unsigned int);
			int (*unlinkat)(int, const char *, int);
			int (*mkdirat)(int, const char *, mode_t);
			int (*mkostemp)(char *, int);
			int (*fchmod)(int, mode_t);
			int (*fchown)(int, uid_t, gid_t);
			int (*flock)(int, int);
			int (*close)(int);
			int (*setenv)(const char *, const char *, int);
			int (*unsetenv)(const char *);
		};

		constexpr SyscallTable kLibc{
		    .openat    = OpenatLibc,
		    .fstat     = ::fstat,
		    .fstatat   = ::fstatat,
		    .fcntl_int = FcntlIntLibc,
		    .read      = ::read,
		    .pread     = ::pread,
		    .write     = ::write,
		    .fsync     = ::fsync,
		    .renameat  = ::renameat,
		    .renameat2 = Renameat2Libc,
		    .unlinkat  = ::unlinkat,
		    .mkdirat   = ::mkdirat,
		    .mkostemp  = ::mkostemp,
		    .fchmod    = ::fchmod,
		    .fchown    = ::fchown,
		    .flock     = ::flock,
		    .close     = ::close,
		    .setenv    = ::setenv,
		    .unsetenv  = ::unsetenv,
		};

		auto CurrentInterceptor() noexcept -> const Interceptor *& {
			constinit static thread_local const Interceptor *interceptor = nullptr;
			return interceptor;
		}

		auto Decide(Syscall call) -> Decision {
			const Interceptor *interceptor = CurrentInterceptor();
			if (interceptor == nullptr || interceptor->decide == nullptr) {
				return {};
			}
			return interceptor->decide(interceptor->context, call);
		}

		// Runs `real` unless the interceptor fails the call; `real` takes the transfer limit.
		template <typename Real>
		auto Run(Syscall call, Real real) -> decltype(real(std::size_t{})) {
			const Decision decision = Decide(call);
			if (decision.error_number != 0) {
				errno = decision.error_number;
				return -1;
			}
			return real(decision.transfer_limit);
		}

	}  // namespace

	void SetInterceptor(const Interceptor *interceptor) noexcept {
		if (interceptor != nullptr && CurrentInterceptor() != nullptr) {
			abort();
		}
		CurrentInterceptor() = interceptor;
	}

	auto Openat(PathAt target, int flags, mode_t mode) -> int {
		return Run(Syscall::kOpenat, [&](std::size_t /*limit*/) -> int {
			return kLibc.openat(target.directory_fd, target.path, flags, mode);
		});
	}

	auto Fstat(int fd, struct stat *stat) -> int {
		return Run(Syscall::kFstat, [&](std::size_t /*limit*/) -> int {
			return kLibc.fstat(fd, stat);
		});
	}

	auto Fstatat(PathAt target, struct stat *stat, int flags) -> int {
		return Run(Syscall::kFstatat, [&](std::size_t /*limit*/) -> int {
			return kLibc.fstatat(target.directory_fd, target.path, stat, flags);
		});
	}

	auto FcntlGetFlags(int fd) -> int {
		return Run(Syscall::kFcntl, [&](std::size_t /*limit*/) -> int {
			return kLibc.fcntl_int(fd, F_GETFL, 0);
		});
	}

	auto FcntlGetDescriptorFlags(int fd) -> int {
		return Run(Syscall::kFcntl, [&](std::size_t /*limit*/) -> int {
			return kLibc.fcntl_int(fd, F_GETFD, 0);
		});
	}

	auto FcntlSetDescriptorFlags(DescriptorFlagUpdate update) -> int {
		return Run(Syscall::kFcntl, [update](std::size_t) -> int {
			return kLibc.fcntl_int(update.descriptor, F_SETFD, update.flags);
		});
	}

	auto DuplicateFdCloseOnExec(int fd) -> int {
		return Run(Syscall::kFcntl, [&](std::size_t /*limit*/) -> int {
			return kLibc.fcntl_int(fd, F_DUPFD_CLOEXEC, 0);
		});
	}

	auto Read(int fd, void *buffer, std::size_t count) -> ssize_t {
		return Run(Syscall::kRead, [&](std::size_t limit) -> ssize_t {
			return kLibc.read(fd, buffer, std::min(count, limit));
		});
	}

	auto Pread(int fd, void *buffer, std::size_t count, off_t offset) -> ssize_t {
		return Run(Syscall::kPread, [&](std::size_t limit) -> ssize_t {
			return kLibc.pread(fd, buffer, std::min(count, limit), offset);
		});
	}

	auto Write(int fd, const void *buffer, std::size_t count) -> ssize_t {
		return Run(Syscall::kWrite, [&](std::size_t limit) -> ssize_t {
			return kLibc.write(fd, buffer, std::min(count, limit));
		});
	}

	auto Fsync(int fd) -> int {
		return Run(Syscall::kFsync, [&](std::size_t /*limit*/) -> int {
			return kLibc.fsync(fd);
		});
	}

	auto Renameat(PathAt from, PathAt to) -> int {
		return Run(Syscall::kRenameat, [&](std::size_t /*limit*/) -> int {
			return kLibc.renameat(from.directory_fd, from.path, to.directory_fd, to.path);
		});
	}

	auto Renameat2(PathAt from, PathAt to, unsigned int flags) -> int {
		return Run(Syscall::kRenameat2, [&](std::size_t /*limit*/) -> int {
			return kLibc.renameat2(from.directory_fd, from.path, to.directory_fd, to.path, flags);
		});
	}

	auto Unlinkat(PathAt target, int flags) -> int {
		return Run(Syscall::kUnlinkat, [&](std::size_t /*limit*/) -> int {
			return kLibc.unlinkat(target.directory_fd, target.path, flags);
		});
	}

	auto Mkdirat(PathAt target, mode_t mode) -> int {
		return Run(Syscall::kMkdirat, [&](std::size_t /*limit*/) -> int {
			return kLibc.mkdirat(target.directory_fd, target.path, mode);
		});
	}

	auto Mkostemp(char *path_template, int flags) -> int {
		return Run(Syscall::kMkostemp, [&](std::size_t /*limit*/) -> int {
			return kLibc.mkostemp(path_template, flags);
		});
	}

	auto Fchmod(int fd, mode_t mode) -> int {
		return Run(Syscall::kFchmod, [&](std::size_t /*limit*/) -> int {
			return kLibc.fchmod(fd, mode);
		});
	}

	auto Fchown(int fd, uid_t owner, gid_t group) -> int {
		return Run(Syscall::kFchown, [&](std::size_t /*limit*/) -> int {
			return kLibc.fchown(fd, owner, group);
		});
	}

	auto Flock(int fd, int operation) -> int {
		return Run(Syscall::kFlock, [&](std::size_t /*limit*/) -> int {
			return kLibc.flock(fd, operation);
		});
	}

	auto Close(int fd) noexcept -> int {
		const Decision decision = Decide(Syscall::kClose);
		const int      result   = kLibc.close(fd);
		// On Linux a close error can occur after the descriptor has already been released.
		// Still close it when injecting a failure so it cannot leak or be closed twice.
		if (decision.error_number != 0) {
			errno = decision.error_number;
			return -1;
		}
		return result;
	}

	auto Setenv(const char *name, const char *value) -> int {
		return Run(Syscall::kSetenv, [name, value](std::size_t) -> int {
			return kLibc.setenv(name, value, 1);
		});
	}

	auto Unsetenv(const char *name) -> int {
		return Run(Syscall::kUnsetenv, [name](std::size_t) -> int {
			return kLibc.unsetenv(name);
		});
	}

	auto SetNoNewPrivileges() -> int {
		return Run(Syscall::kNoNewPrivileges, [](std::size_t) -> int {
			return ::prctl(PR_SET_NO_NEW_PRIVS, 1UL, 0UL, 0UL, 0UL);
		});
	}

	auto Initgroups(const char *name, gid_t group) -> int {
		return Run(Syscall::kInitgroups, [name, group](std::size_t) -> int {
			return ::initgroups(name, group);
		});
	}

	auto PipeCloseOnExec(std::array<int, 2> &pipe) -> int {
		return Run(Syscall::kPipe2, [&pipe](std::size_t) -> int {
			return ::pipe2(pipe.data(), O_CLOEXEC);
		});
	}

	auto Fork() -> pid_t {
		return Run(Syscall::kFork, [](std::size_t) -> pid_t {
			return ::fork();
		});
	}

	auto PosixSpawn(pid_t &child, const SpawnRequest &request) -> int {
		const auto error = Run(Syscall::kPosixSpawn, [&](std::size_t) -> int {
			return ::posix_spawn(&child, request.program, nullptr, nullptr, request.argv,
			                     request.envp);
		});
		return error == -1 ? errno : error;
	}

	auto Waitpid(pid_t child, int &status) -> pid_t {
		return Run(Syscall::kWaitpid, [&](std::size_t) -> pid_t {
			return ::waitpid(child, &status, 0);
		});
	}

	auto ShouldAttemptWarning() noexcept -> bool {
		// syslog has no error result. Fault tests can still model a dropped warning.
		return Decide(Syscall::kSyslog).error_number == 0;
	}

}  // namespace howdy::native::syscalls
