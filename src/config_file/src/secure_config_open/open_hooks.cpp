#include "secure_config_open/internal.hpp"

#include <functional>

namespace howdy::native::config_file_internal {

	auto AfterOpenHook() -> const std::function<void()> *& {
		static constinit thread_local const std::function<void()> *hook = nullptr;
		return hook;
	}

}  // namespace howdy::native::config_file_internal
