#pragma once

#include "support/syscall.hpp"

#include <array>
#include <cstddef>
#include <limits>

#include <sys/stat.h>
#include <sys/types.h>

// The calls support makes to libc, each through one table so a test can make any of them fail
// (howdy_support_testing). Nothing outside support includes this header.
namespace howdy::native::syscalls {

	// What an interceptor wants done with one call: fail it with `error_number`, or let it run
	// moving at most `transfer_limit` bytes.
	struct Decision {
		int         error_number   = 0;
		std::size_t transfer_limit = std::numeric_limits<std::size_t>::max();
	};

	struct Interceptor {
		void *context                                   = nullptr;
		Decision (*decide)(void *context, Syscall call) = nullptr;
	};

	// Installs `interceptor` for later calls on this thread, or removes it when null. Only
	// howdy_support_testing calls this.
	void SetInterceptor(const Interceptor *interceptor) noexcept;

	struct PathAt {
		int         directory_fd;
		const char *path;
	};

	[[nodiscard]] auto Openat(PathAt target, int flags, mode_t mode = 0) -> int;
	[[nodiscard]] auto Fstat(int fd, struct stat *stat) -> int;
	[[nodiscard]] auto Fstatat(PathAt target, struct stat *stat, int flags) -> int;
	[[nodiscard]] auto FcntlGetFlags(int fd) -> int;
	[[nodiscard]] auto FcntlGetDescriptorFlags(int fd) -> int;

	struct DescriptorFlagUpdate {
		int descriptor;
		int flags;
	};

	[[nodiscard]] auto FcntlSetDescriptorFlags(DescriptorFlagUpdate update) -> int;
	[[nodiscard]] auto DuplicateFdCloseOnExec(int fd) -> int;
	[[nodiscard]] auto Read(int fd, void *buffer, std::size_t count) -> ssize_t;
	[[nodiscard]] auto Pread(int fd, void *buffer, std::size_t count, off_t offset) -> ssize_t;
	[[nodiscard]] auto Write(int fd, const void *buffer, std::size_t count) -> ssize_t;
	[[nodiscard]] auto Fsync(int fd) -> int;
	[[nodiscard]] auto Renameat(PathAt from, PathAt to) -> int;
	// -1 with errno ENOSYS when the build has no renameat2.
	[[nodiscard]] auto Renameat2(PathAt from, PathAt to, unsigned int flags) -> int;
	[[nodiscard]] auto Unlinkat(PathAt target, int flags) -> int;
	[[nodiscard]] auto Mkdirat(PathAt target, mode_t mode) -> int;
	[[nodiscard]] auto Mkostemp(char *path_template, int flags) -> int;
	[[nodiscard]] auto Fchmod(int fd, mode_t mode) -> int;
	[[nodiscard]] auto Fchown(int fd, uid_t owner, gid_t group) -> int;
	[[nodiscard]] auto Flock(int fd, int operation) -> int;

	[[nodiscard]] auto Close(int fd) noexcept -> int;
	[[nodiscard]] auto Setenv(const char *name, const char *value) -> int;
	[[nodiscard]] auto Unsetenv(const char *name) -> int;

	[[nodiscard]] auto SetNoNewPrivileges() -> int;
	[[nodiscard]] auto Initgroups(const char *name, gid_t group) -> int;
	[[nodiscard]] auto PipeCloseOnExec(std::array<int, 2> &pipe) -> int;
	[[nodiscard]] auto Fork() -> pid_t;

	struct SpawnRequest {
		const char  *program;
		char *const *argv;
		char *const *envp;
	};

	[[nodiscard]] auto PosixSpawn(pid_t &child, const SpawnRequest &request) -> int;
	[[nodiscard]] auto Waitpid(pid_t child, int &status) -> pid_t;

	[[nodiscard]] auto ShouldAttemptWarning() noexcept -> bool;

}  // namespace howdy::native::syscalls
