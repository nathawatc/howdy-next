#include "runtime_paths/runtime_paths.hpp"

#include "base/absolute_path.hpp"
#include "install_paths/install_paths.hpp"
#include "support/credentials.hpp"
#include "support/environment.hpp"

#include <expected>
#include <filesystem>
#include <utility>

namespace howdy::native {

	namespace {

		auto SelectRuntimePath(const char *env_name, const std::filesystem::path &configured_path)
		    -> RuntimePathResult {
			auto selected = configured_path;
			if (credentials::IdsAreUnelevated()) {
				if (const auto value = environment::SecureGetEnv(env_name)) {
					std::filesystem::path candidate(*value);
					if (candidate.is_absolute()) {
						selected = std::move(candidate);
					}
				}
			}
			if (auto parsed = AbsolutePath::Parse(selected.native())) {
				return std::move(*parsed);
			}
			return std::unexpected(std::move(selected));
		}

	}  // namespace

	auto ResolveConfigPath() -> RuntimePathResult {
		return SelectRuntimePath(kConfigPathEnvVar, kConfiguredConfigPath);
	}

	auto ResolveModelsDir() -> RuntimePathResult {
		return SelectRuntimePath(kModelsDirEnvVar, kConfiguredModelsDir);
	}

	auto ResolveUserModelsDir() -> RuntimePathResult {
		return SelectRuntimePath(kUserModelsDirEnvVar, kConfiguredUserModelsDir);
	}

	auto ResolveLogPath() -> RuntimePathResult {
		return SelectRuntimePath(kLogPathEnvVar, kConfiguredLogPath);
	}

}  // namespace howdy::native
