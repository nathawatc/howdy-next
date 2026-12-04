#pragma once

#include "config/config_utils.hpp"
#include "config/runtime_config_loader.hpp"
#include "config_file/secure_config_open.hpp"
#include "support/file_security/validation_root.hpp"

#include <filesystem>
#include <optional>
#include <string>

#include <sys/types.h>

namespace howdy::test::config_input {

	inline auto CheckSecureConfigPath(const std::filesystem::path &path, std::optional<uid_t> owner,
	                                  const native::file_security_internal::ValidationRoot &root)
	    -> native::ConfigPathCheckResult {
		const auto source = native::ParseConfigFilePath(path.native());
		return source ? native::CheckSecureConfigPath(*source, owner, root) : source.error();
	}

	inline auto LoadRuntimeConfig(const std::filesystem::path &path, std::optional<uid_t> owner,
	                              const native::file_security_internal::ValidationRoot &root = {})
	    -> native::RuntimeConfigLoadResult {
		const auto source = native::ParseConfigFilePath(path.native());
		if (!source) {
			return {
			    .path          = path,
			    .error_message = source.error().error_message,
			    .error_code    = source.error().error_code,
			};
		}
		return native::LoadRuntimeConfig(*source, owner, root);
	}

	inline auto UpdateConfigValue(const std::filesystem::path       &path,
	                              const native::ConfigValueUpdate   &update,
	                              const native::ConfigUpdateOptions &options = {})
	    -> native::ConfigWriteResult {
		const auto source = native::ParseConfigFilePath(path.native());
		if (!source) {
			return {
			    .status  = native::ConfigWriteStatus::kInsecurePath,
			    .message = source.error().error_message,
			};
		}
		return native::UpdateConfigValue(*source, update, options);
	}

	inline auto ReplaceConfigContentAtomically(const std::filesystem::path        &path,
	                                           const std::string                  &content,
	                                           const native::ConfigReplaceOptions &options = {})
	    -> native::ConfigWriteResult {
		const auto source = native::ParseConfigFilePath(path.native());
		if (!source) {
			return {
			    .status  = native::ConfigWriteStatus::kInsecurePath,
			    .message = source.error().error_message,
			};
		}
		return native::ReplaceConfigContentAtomically(*source, content, options);
	}

}  // namespace howdy::test::config_input
