#pragma once

#include "base/bit_flags.hpp"
#include "protocol/compare_descriptors.hpp"
#include "support/scoped_fd.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <filesystem>

#include <fcntl.h>
#include <unistd.h>

#include <sys/socket.h>

namespace howdy::test::compare {

	// Test-owned descriptors live at or above this number, so placing one at a protocol number
	// (the verdict socket, config or model) never closes another.
	inline constexpr int kAboveProtocolFds = howdy::native::compare_descriptors::kFirstUnusedFd;

	// Moves `fd` above the protocol numbers and closes the original.
	inline auto RaiseAboveProtocol(int fd) -> howdy::native::ScopedFd {
		const howdy::native::ScopedFd original(fd);
		Require(original.Valid(), "open protocol fixture descriptor");
		howdy::native::ScopedFd raised(fcntl(fd, F_DUPFD_CLOEXEC, kAboveProtocolFds));
		Require(raised.Valid(), "move fixture descriptor above protocol slots");
		return raised;
	}

	inline auto OpenAboveProtocol(const std::filesystem::path &path, int flags)
	    -> howdy::native::ScopedFd {
		return RaiseAboveProtocol(
		    open(path.c_str(), howdy::native::CombineBitsAs<int>(flags, O_CLOEXEC)));
	}

	struct VerdictPair {
		howdy::native::ScopedFd pam_end;
		howdy::native::ScopedFd compare_end;
	};

	// A verdict socket pair as PAM makes it, both ends above the protocol numbers.
	inline auto MakeVerdictPair() -> VerdictPair {
		std::array<int, 2> sockets{-1, -1};
		Require(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0,
		                   sockets.data()) == 0,
		        "create verdict socket pair");
		return {
		    .pam_end     = RaiseAboveProtocol(sockets.at(0)),
		    .compare_end = RaiseAboveProtocol(sockets.at(1)),
		};
	}

	// Puts `source` at `number` for one compare run, as PAM hands it over, or closes `number` when
	// `source` is negative. Destruction puts back whatever the test process had there; compare may
	// already have closed `number` itself.
	class ScopedDescriptorAt {
	public:
		// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
		ScopedDescriptorAt(int number, int source)
		    : number_(number)
		    , saved_(fcntl(number, F_DUPFD_CLOEXEC, kAboveProtocolFds)) {
			Require(saved_.Valid() || errno == EBADF, "save original protocol slot");
			if (source < 0) {
				Require(!saved_.Valid() || close(number_) == 0, "clear protocol slot");
			} else {
				Require(dup2(source, number_) == number_, "place protocol descriptor");
			}
		}

		ScopedDescriptorAt(const ScopedDescriptorAt &)                     = delete;
		auto operator=(const ScopedDescriptorAt &) -> ScopedDescriptorAt & = delete;
		ScopedDescriptorAt(ScopedDescriptorAt &&)                          = delete;
		auto operator=(ScopedDescriptorAt &&) -> ScopedDescriptorAt &      = delete;

		~ScopedDescriptorAt() {
			const bool restored = saved_.Valid() ? dup2(saved_.Get(), number_) == number_
			                                     : close(number_) == 0 || errno == EBADF;
			if (!Expect(restored, "restore original protocol slot")) {
				std::abort();
			}
		}

	private:
		int                     number_;
		howdy::native::ScopedFd saved_;
	};

	// Whether `fd` is currently an open descriptor in this process.
	inline auto DescriptorOpen(int fd) -> bool {
		const int flags = fcntl(fd, F_GETFD);
		Require(flags >= 0 || errno == EBADF, "inspect protocol descriptor");
		return flags >= 0;
	}

}  // namespace howdy::test::compare
