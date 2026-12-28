#include "compare_test/compare_privileges_test_groups.hpp"
#include "compare_test/compare_privileges_test_support.hpp"
#include "privileges/dependencies.hpp"
#include "protocol/compare_exit.hpp"
#include "support/eintr.hpp"
#include "test_support.hpp"

#include <array>
#include <cstdlib>

#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/wait.h>

namespace {

	using howdy::native::CompareExit;
	using howdy::test::Expect;
	using howdy::test::compare_privileges::FakePrivilegeContext;
	using howdy::test::compare_privileges::MakeDependencies;
	using howdy::test::compare_privileges::SetNonRootIdentity;

	auto MarkerFd() -> int & {
		static int fd = -1;
		return fd;
	}

	void WriteMarker() {
		if (howdy::native::RetryOnEintr([] -> ssize_t {
			    return write(MarkerFd(), "x", 1);
		    }) != 1) {
			_exit(EXIT_FAILURE);
		}
	}

	struct DestructorMarker {
		DestructorMarker()                                             = default;
		DestructorMarker(const DestructorMarker &)                     = delete;
		auto operator=(const DestructorMarker &) -> DestructorMarker & = delete;
		DestructorMarker(DestructorMarker &&)                          = delete;
		auto operator=(DestructorMarker &&) -> DestructorMarker &      = delete;

		~DestructorMarker() {
			WriteMarker();
		}
	};

	auto TestProductionNonRootIdentityFatalUsesExit() -> bool {
		std::array<int, 2> pipe_fds{};
		if (pipe2(pipe_fds.data(), O_CLOEXEC) != 0) {
			return Expect(false, "fatal regression pipe creation succeeds");
		}

		const pid_t child = fork();
		if (child < 0) {
			close(pipe_fds.at(0));
			close(pipe_fds.at(1));
			return Expect(false, "fatal regression fork succeeds");
		}
		if (child == 0) {
			if (close(pipe_fds.at(0)) != 0) {
				_exit(EXIT_FAILURE);
			}
			MarkerFd() = pipe_fds.at(1);
			if (std::atexit(WriteMarker) != 0) {
				_exit(EXIT_FAILURE);
			}
			DestructorMarker const marker;
			const int              null_fd = open("/dev/null", O_WRONLY | O_CLOEXEC);
			if (null_fd < 0 || MarkerFd() == STDERR_FILENO || dup2(null_fd, STDERR_FILENO) < 0) {
				_exit(EXIT_FAILURE);
			}
			if (null_fd != STDERR_FILENO && close(null_fd) != 0) {
				_exit(EXIT_FAILURE);
			}

			FakePrivilegeContext context;
			SetNonRootIdentity(context);
			context.uids.at(2) = 0;
			auto dependencies  = MakeDependencies(context);
			dependencies.fatal_exit =
			    howdy::native::compare_privileges_internal::FatalComparePrivilegeFailure;
			(void)howdy::native::compare_privileges_internal::DropComparePrivileges(dependencies);
			_exit(99);
		}

		bool ok     = Expect(close(pipe_fds.at(1)) == 0, "close parent marker writer");
		int  status = 0;
		if (howdy::native::RetryOnEintr([&] -> pid_t {
			    return waitpid(child, &status, 0);
		    }) != child) {
			close(pipe_fds.at(0));
			return Expect(false, "reap fatal child");
		}
		char       marker       = 0;
		const auto marker_count = howdy::native::RetryOnEintr([&] -> ssize_t {
			return read(pipe_fds.at(0), &marker, 1);
		});
		ok &= Expect(close(pipe_fds.at(0)) == 0, "close parent marker reader");
		ok &= Expect(WIFEXITED(status) &&
		                 WEXITSTATUS(status) == static_cast<int>(CompareExit::kAbort),
		             "fatal child exits with CompareExit::kAbort");
		ok &= Expect(marker_count == 0, "fatal _exit skips destructor and atexit handlers");
		return ok;
	}

}  // namespace

auto RunComparePrivilegesFatalTests() -> bool {
	return TestProductionNonRootIdentityFatalUsesExit();
}
