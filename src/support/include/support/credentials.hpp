#pragma once

#include <sys/types.h>

namespace howdy::native::credentials {

	[[nodiscard]] auto RealUid() noexcept -> uid_t;
	[[nodiscard]] auto EffectiveUid() noexcept -> uid_t;
	[[nodiscard]] auto RealGid() noexcept -> gid_t;
	[[nodiscard]] auto EffectiveGid() noexcept -> gid_t;
	[[nodiscard]] auto IdsAreUnelevated() noexcept -> bool;

}  // namespace howdy::native::credentials
