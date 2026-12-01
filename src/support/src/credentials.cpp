#include "support/credentials.hpp"

#include <unistd.h>

#include <sys/types.h>

namespace howdy::native::credentials {

	auto RealUid() noexcept -> uid_t {
		return getuid();
	}

	auto EffectiveUid() noexcept -> uid_t {
		return geteuid();
	}

	auto RealGid() noexcept -> gid_t {
		return getgid();
	}

	auto EffectiveGid() noexcept -> gid_t {
		return getegid();
	}

	auto IdsAreUnelevated() noexcept -> bool {
		return EffectiveUid() == RealUid() && EffectiveGid() == RealGid();
	}

}  // namespace howdy::native::credentials
