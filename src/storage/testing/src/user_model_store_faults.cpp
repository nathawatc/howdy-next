#include "storage_testing/user_model_store_faults.hpp"

#include "storage/user_model_store.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "user_model_store/store_config.hpp"
#include "user_model_store/store_hooks.hpp"

#include <memory>
#include <utility>

namespace howdy::native::user_model_store_testing {

	auto MakeUserModelStoreWithFaults(LegacyUserModelLocation location, Hooks hooks)
	    -> UserModelStore {
		user_model_store_internal::StoreHooks overrides{
		    .before_read_open             = std::move(hooks.before_read_open),
		    .before_lock                  = std::move(hooks.before_lock),
		    .after_lock_before_revalidate = std::move(hooks.after_lock_before_revalidate),
		    .before_write_staging         = std::move(hooks.before_write_staging),
		    .before_write_commit          = std::move(hooks.before_write_commit),
		    .after_write_identity_check   = std::move(hooks.after_write_identity_check),
		    .before_delete_commit         = std::move(hooks.before_delete_commit),
		    .fail_write                   = hooks.fail_write,
		    .fail_fsync                   = hooks.fail_fsync,
		    .fail_parent_sync             = hooks.fail_parent_sync,
		    .fail_write_cleanup           = hooks.fail_write_cleanup,
		    .fail_delete_unlink           = hooks.fail_delete_unlink,
		    .exchange_errno               = hooks.exchange_errno,
		    .rollback_exchange_errno      = hooks.rollback_exchange_errno,
		    .create_errno                 = hooks.create_errno,
		};
		return UserModelStore(std::make_shared<const UserModelStoreConfig>(
		    UserModelStoreConfig{std::move(location), std::move(overrides)}));
	}

}  // namespace howdy::native::user_model_store_testing
