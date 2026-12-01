#pragma once

#include "protocol/inherited_fd.hpp"

#include <sys/types.h>

namespace howdy::native::compare_verdict {

	// PAM hands compare one end of a private unix socket pair at kFd and sets kEnvironmentEntry.
	// Right before it exits, compare writes its exit code there as one byte. PAM reads that byte
	// only when the PAM application reaped compare and took the exit status with it (for example
	// a host with SIGCHLD set to SIG_IGN), and accepts it only as the one byte the socket held;
	// otherwise the exit status decides. A socket, unlike a pipe, cannot be reopened through
	// /proc/<pid>/fd, so another process cannot add a byte of its own.
	inline constexpr int  kFd               = 3;
	inline constexpr auto kEnvironmentName  = "HOWDY_COMPARE_VERDICT_FD";
	inline constexpr auto kEnvironmentValue = "3";
	inline constexpr auto kEnvironmentEntry = "HOWDY_COMPARE_VERDICT_FD=3";

	static_assert(InheritedFdEntryMatches(kFd, kEnvironmentName, kEnvironmentValue,
	                                      kEnvironmentEntry));

	// The report rechecks the original socket's identity so it cannot write on a reused number.
	class VerdictSocket final {
	public:
		[[nodiscard]] auto IsAnnounced() const noexcept -> bool {
			return announced_;
		}

		[[nodiscard]] auto Report(int exit_code) const noexcept -> int;

	private:
		friend auto FindVerdictSocket() noexcept -> VerdictSocket;
		VerdictSocket() = default;

		struct Identity {
			dev_t device;
			ino_t inode;
		};

		explicit VerdictSocket(Identity identity) noexcept
		    : announced_(true)
		    , identity_(identity) {}

		bool     announced_ = false;
		Identity identity_{};
	};

	[[nodiscard]] auto FindVerdictSocket() noexcept -> VerdictSocket;

}  // namespace howdy::native::compare_verdict
