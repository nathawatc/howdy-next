#pragma once

#include <functional>

namespace howdy::native::config_file_internal {

	[[nodiscard]] auto AfterOpenHook() -> const std::function<void()> *&;

}  // namespace howdy::native::config_file_internal
