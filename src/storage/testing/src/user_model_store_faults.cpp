#include "storage_testing/user_model_store_faults.hpp"

#include "storage/user_model_store.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "user_model_store/store_config.hpp"

#include <memory>
#include <utility>

namespace howdy::native::user_model_store_testing {

	auto MakeUserModelStoreWithFaults(LegacyUserModelLocation location, Hooks hooks)
	    -> UserModelStore {
		return UserModelStore(std::make_shared<const UserModelStoreConfig>(
		    UserModelStoreConfig{std::move(location), std::move(hooks)}));
	}

}  // namespace howdy::native::user_model_store_testing
