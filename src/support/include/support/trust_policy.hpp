#pragma once

#include <optional>

#include <sys/types.h>

namespace howdy::native {

	struct TrustPolicy {
		std::optional<uid_t> owner;
		mode_t               forbidden_mode = 0022;
		bool                 allow_empty    = true;
	};

}  // namespace howdy::native
