#include "config_file_testing/open_hooks.hpp"

#include "secure_config_open/internal.hpp"

#include <utility>

namespace howdy::native::config_file_testing {

	ScopedHooks::ScopedHooks(AfterOpenBeforeRead hook)
	    : hook_(std::move(hook))
	    , previous_(std::exchange(config_file_internal::AfterOpenHook(), &hook_)) {}

	ScopedHooks::~ScopedHooks() {
		config_file_internal::AfterOpenHook() = previous_;
	}

}  // namespace howdy::native::config_file_testing
