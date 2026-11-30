#pragma once

#include <functional>

namespace howdy::native::config_file_testing {

	// Runs between opening the config and checking it, in OpenSecureConfigForRead only, so tests
	// can replace the file in that window. Link howdy_config_file_testing to use it.

	using AfterOpenBeforeRead = std::function<void()>;

	[[nodiscard]] auto Current() -> AfterOpenBeforeRead &;

	class ScopedHooks {
	public:
		explicit ScopedHooks(AfterOpenBeforeRead hook);
		ScopedHooks(const ScopedHooks &)                     = delete;
		auto operator=(const ScopedHooks &) -> ScopedHooks & = delete;
		ScopedHooks(ScopedHooks &&)                          = delete;
		auto operator=(ScopedHooks &&) -> ScopedHooks &      = delete;
		~ScopedHooks();

	private:
		AfterOpenBeforeRead previous_;
	};

}  // namespace howdy::native::config_file_testing
