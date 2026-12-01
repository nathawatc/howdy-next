#pragma once

#include <optional>

#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::native {

	struct TrustPolicy {
		std::optional<uid_t> owner;
		mode_t               forbidden_mode = S_IWGRP | S_IWOTH;
		bool                 allow_empty    = true;
	};

}  // namespace howdy::native
