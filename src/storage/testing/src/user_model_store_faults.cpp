#include "storage_testing/user_model_store_faults.hpp"

#include "storage/user_model_location.hpp"
#include "storage/user_model_store.hpp"
#include "user_model_store/store_config.hpp"

#include <memory>
#include <utility>

namespace howdy::native::user_model_store_testing {

	auto MakeUserModelStoreWithFaults(UserModelLocation location, Hooks hooks) -> UserModelStore {
		return UserModelStore(std::make_shared<const UserModelStoreConfig>(
		    UserModelStoreConfig{std::move(location), std::move(hooks)}));
	}

}  // namespace howdy::native::user_model_store_testing
