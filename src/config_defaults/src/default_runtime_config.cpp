#include "config_defaults/default_runtime_config.hpp"

#include "config/runtime_config_loader.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "support/file_security.hpp"

namespace howdy::native {

	auto LoadRuntimeConfig() -> RuntimeConfigLoadResult {
		const auto path = ResolveConfigPath();
		if (!path) {
			return {
			    .path          = path.error(),
			    .error_message = "Invalid config path: " + path.error().string(),
			};
		}
		return LoadRuntimeConfig(*path, DefaultSecureOwnerUid());
	}

}  // namespace howdy::native
