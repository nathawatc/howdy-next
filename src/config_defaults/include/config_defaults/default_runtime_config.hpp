#pragma once

// PAM must load the config only from its configured path, never from environment overrides
// (INV-PAM-CFG-001). pam_explicit_config_path defines this macro for every PAM target.
#ifdef HOWDY_RUNTIME_CONFIG_EXPLICIT_PATH_ONLY
#	error                                                                                          \
	    "config_defaults resolves the config path from the environment; PAM loads only its explicit path (INV-PAM-CFG-001)"
#endif

#include "config/runtime_config_loader.hpp"

namespace howdy::native {

	// Loads the runtime config from the path runtime_paths resolves (environment override, else
	// the configured install path), owned by the default secure owner.
	[[nodiscard]] auto LoadRuntimeConfig() -> RuntimeConfigLoadResult;

}  // namespace howdy::native
