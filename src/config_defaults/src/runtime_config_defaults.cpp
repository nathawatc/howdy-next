#include "config_defaults/runtime_config_defaults.hpp"

#include "config/runtime_config_loader.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "support/file_security.hpp"

namespace howdy::native {

	auto LoadRuntimeConfig() -> RuntimeConfigLoadResult {
		return LoadRuntimeConfig(ResolveConfigPath(), DefaultSecureOwnerUid());
	}

}  // namespace howdy::native
