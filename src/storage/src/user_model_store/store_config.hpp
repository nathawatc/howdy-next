#pragma once

#include "storage_readiness/user_model_location.hpp"
#include "storage_testing/user_model_store_faults.hpp"

namespace howdy::native {

	// A store's location and its fault hooks, which are empty except in stores built by
	// user_model_store_testing::MakeUserModelStoreWithFaults.
	struct UserModelStoreConfig : LegacyUserModelLocation {
		user_model_store_testing::Hooks hooks;
	};

}  // namespace howdy::native
