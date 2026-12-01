#include "protocol/compare_verdict.hpp"

#include "base/bit_flags.hpp"
#include "support/eintr.hpp"
#include "support/environment.hpp"

#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::native::compare_verdict {

	// The verdict socket PAM handed compare (protocol/compare_verdict.hpp), if any: the
	// environment announces it and the descriptor is an AF_UNIX SOCK_SEQPACKET socket open for
	// reading and writing. Checked before compare opens anything, so the descriptor cannot be one
	// of compare's own files.
	auto FindVerdictSocket() noexcept -> VerdictSocket {
		using howdy::native::compare_verdict::kFd;
		if (!environment::EnvMatches(kEnvironmentName, kEnvironmentValue)) {
			return {};
		}
		struct stat status{};
		const int   flags = fcntl(kFd, F_GETFL);
		if (flags < 0 ||
		    howdy::native::MaskedBits(flags, O_ACCMODE) !=
		        howdy::native::BitRepresentation(O_RDWR) ||
		    fstat(kFd, &status) != 0 || !S_ISSOCK(status.st_mode)) {
			return {};
		}
		int       domain = -1;
		int       type   = -1;
		socklen_t length = sizeof(domain);
		if (getsockopt(kFd, SOL_SOCKET, SO_DOMAIN, &domain, &length) != 0 || domain != AF_UNIX) {
			return {};
		}
		length = sizeof(type);
		if (getsockopt(kFd, SOL_SOCKET, SO_TYPE, &type, &length) != 0 || type != SOCK_SEQPACKET) {
			return {};
		}
		const VerdictSocket verdict({.device = status.st_dev, .inode = status.st_ino});
		return verdict;
	}

	// Also reports the exit code on the verdict socket, so PAM still learns it if the application
	// reaps compare first. Best effort: a failed write leaves PAM with only the exit status, which
	// fails closed when it is gone. Suppress SIGPIPE around write() via sigaction (allowed by
	// seccomp) so a closed peer turns into EPIPE instead of killing compare before it returns.
	auto VerdictSocket::Report(int exit_code) const noexcept -> int {
		struct stat status{};
		if (announced_ && fstat(howdy::native::compare_verdict::kFd, &status) == 0 &&
		    S_ISSOCK(status.st_mode) && status.st_dev == identity_.device &&
		    status.st_ino == identity_.inode) {
			struct sigaction ignore_pipe{};
			ignore_pipe.sa_handler = SIG_IGN;
			sigemptyset(&ignore_pipe.sa_mask);
			struct sigaction previous_pipe{};
			const bool       suppressed = sigaction(SIGPIPE, &ignore_pipe, &previous_pipe) == 0;
			const auto       verdict    = static_cast<unsigned char>(exit_code);
			(void)howdy::native::RetryOnEintr([&] -> ssize_t {
				return write(howdy::native::compare_verdict::kFd, &verdict, sizeof(verdict));
			});
			if (suppressed) {
				(void)sigaction(SIGPIPE, &previous_pipe, nullptr);
			}
		}
		return exit_code;
	}

}  // namespace howdy::native::compare_verdict
