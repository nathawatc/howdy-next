#pragma once

#include "support/file_security/validation_root.hpp"

#include <filesystem>

#include <sys/types.h>

namespace howdy::native {

	// Where a user-model store lives and who must own it. Carries no test hooks: those exist only
	// in stores built by storage_testing's MakeUserModelStoreWithFaults.
	struct UserModelLocation {
		std::filesystem::path                  models_dir;
		uid_t                                  owner_uid = 0;
		file_security_internal::ValidationRoot validation_root;
	};

}  // namespace howdy::native
