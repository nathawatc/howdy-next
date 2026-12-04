#include "runtime/runtime_session.hpp"

#include "base/absolute_path.hpp"
#include "base/user_names.hpp"
#include "config/runtime_config_loader.hpp"
#include "config_file/secure_config_open.hpp"
#include "config_file/verified_config_fd.hpp"
#include "protocol/runtime_descriptor_message.hpp"
#include "runtime/auth_helper_process.hpp"
#include "runtime_descriptors/runtime_descriptors.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/user_model_path.hpp"
#include "storage_readiness/verified_model_fd.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <expected>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <unistd.h>

#include <sys/syslog.h>
#include <sys/types.h>

namespace {

	using howdy::native::runtime_descriptor_message::ModelState;

	auto OpenInProcessDependency([[maybe_unused]] void *context, std::string_view username,
	                             const howdy::pam::RuntimeSessionPaths &paths,
	                             howdy::pam::RuntimeDescriptorSet      *descriptors) -> bool {
		auto opened = howdy::native::runtime_descriptors::OpenRuntimeDescriptors(
		    howdy::native::ModelUserName::Parse(username),
		    {
		        .config = paths.ConfigPath(),
		        .user_models =
		            howdy::native::UserModelLocation{
		                .models_dir = paths.UserModelsDir(),
		                .owner_uid  = 0,
		            },
		        .config_owner_uid = 0,
		    });
		if (!opened.ok || !opened.config) {
			syslog(LOG_AUTHPRIV | LOG_ERR, "pam_howdy: %s", opened.error_message.c_str());
			return false;
		}
		descriptors->config      = std::move(*opened.config).TakeDescriptor();
		descriptors->model_state = opened.model_state;
		descriptors->model =
		    opened.model ? std::move(*opened.model).TakeDescriptor() : howdy::native::ScopedFd{};
		descriptors->model_message = std::move(opened.model_message);
		return true;
	}

	auto OpenThroughHelperDependency([[maybe_unused]] void *context, std::string_view username,
	                                 howdy::pam::RuntimeDescriptorSet *descriptors) -> bool {
		return howdy::pam::auth_helper_process::OpenRuntimeDescriptors(username, descriptors);
	}

	auto LoadRuntimeConfigDependency([[maybe_unused]] void                 *context,
	                                 const howdy::native::VerifiedConfigFd &config,
	                                 const std::filesystem::path           &display_path)
	    -> howdy::native::RuntimeConfigLoadResult {
		return howdy::native::LoadRuntimeConfigFromFd(config, display_path);
	}

	auto EffectiveUidDependency([[maybe_unused]] void *context) -> uid_t {
		return geteuid();
	}

	// The raw transport representation ends here. Retain the checked owners for compare spawn.
	struct VerifiedSession {
		howdy::native::VerifiedConfigFd               config;
		std::optional<howdy::native::VerifiedModelFd> model;
	};

	auto VerifyDescriptors(howdy::pam::RuntimeDescriptorSet      &descriptors,
	                       const howdy::pam::RuntimeSessionPaths &paths, std::string_view username,
	                       uid_t owner_uid) -> std::expected<VerifiedSession, std::string> {
		if (!descriptors.config.Valid()) {
			return std::unexpected(std::string("Runtime config descriptor is missing"));
		}
		const bool ready = descriptors.model_state == ModelState::kReady;
		if (ready != descriptors.model.Valid()) {
			return std::unexpected(
			    std::string(ready ? "Ready user model has no descriptor"
				                  : "User model descriptor came with a model that is not ready"));
		}
		auto config =
		    howdy::native::VerifyInheritedConfigFd(std::move(descriptors.config), owner_uid);
		if (!config) {
			return std::unexpected(howdy::native::DescribeSecureOpenError(
			    config.error(), "Runtime config descriptor", paths.ConfigPath().Path(), owner_uid));
		}
		std::optional<howdy::native::VerifiedModelFd> model;
		if (ready) {
			auto checked =
			    howdy::native::VerifyInheritedModelFd(std::move(descriptors.model), owner_uid);
			if (!checked) {
				const auto user = howdy::native::ModelUserName::Parse(username);
				const auto model_path =
				    user ? howdy::native::ResolveUserModelPath(paths.UserModelsDir(), *user)
					     : std::nullopt;
				const auto display = model_path ? model_path->Path() : paths.UserModelsDir().Path();
				return std::unexpected(howdy::native::DescribeSecureOpenError(
				    checked.error(), "User model descriptor", display, owner_uid));
			}
			model = std::move(*checked);
		}
		return VerifiedSession{.config = std::move(*config), .model = std::move(model)};
	}

}  // namespace

namespace howdy::pam {

	auto RuntimeSessionPaths::Parse(RawRuntimeSessionPaths raw)
	    -> std::expected<RuntimeSessionPaths, std::string> {
		auto config = howdy::native::ParseConfigFilePath(raw.config_path);
		if (!config) {
			return std::unexpected(std::move(config.error().error_message));
		}
		auto models_dir = howdy::native::AbsolutePath::Parse(raw.user_models_dir);
		if (!models_dir) {
			if (raw.user_models_dir.contains('\0')) {
				return std::unexpected(std::string("User models directory must not contain NUL"));
			}
			if (!raw.user_models_dir.starts_with('/')) {
				return std::unexpected(std::string("User models directory path must be absolute"));
			}
			return std::unexpected(
			    std::string("User models directory path must not contain '.' or '..' components, "
				            "repeated or trailing separators"));
		}
		return RuntimeSessionPaths(std::move(*config), std::move(*models_dir));
	}

	RuntimeSession::RuntimeSession(RuntimeSessionPaths paths, uid_t trusted_owner_uid,
	                               RuntimeSessionOperations operations)
	    : paths_(std::move(paths))
	    , trusted_owner_uid_(trusted_owner_uid)
	    , operations_(operations) {}

	RuntimeSession::~RuntimeSession() = default;

	auto RuntimeSession::LoadForUser(std::string_view username) -> RuntimeSessionLoadResult {
		if (load_started_) {
			return {.status = RuntimeSessionLoadStatus::kAlreadyLoaded};
		}
		load_started_ = true;

		RuntimeDescriptorSet opened;
		const bool           in_process = operations_.EffectiveUid() == 0;
		const bool opened_ok = in_process ? operations_.OpenInProcess(username, paths_, &opened)
		                                  : operations_.OpenThroughHelper(username, &opened);
		if (!opened_ok) {
			return {.status = RuntimeSessionLoadStatus::kOpenFailed};
		}
		auto verified = VerifyDescriptors(opened, paths_, username, trusted_owner_uid_);
		if (!verified) {
			return {
			    .status        = RuntimeSessionLoadStatus::kOpenFailed,
			    .error_message = std::move(verified.error()),
			};
		}

		auto config_result =
		    operations_.LoadRuntimeConfig(verified->config, paths_.ConfigPath().Path());
		const bool config_ok =
		    config_result.status == howdy::native::RuntimeConfigLoadStatus::kOk &&
		    config_result.config.has_value();
		if (config_ok) {
			config_        = std::move(verified->config);
			model_         = std::move(verified->model);
			model_state_   = opened.model_state;
			model_message_ = std::move(opened.model_message);
		}
		return {
		    .status        = config_ok ? RuntimeSessionLoadStatus::kOk
			                           : RuntimeSessionLoadStatus::kConfigLoadFailed,
		    .config_result = std::move(config_result),
		};
	}

	auto RuntimeSession::ModelState() const
	    -> howdy::native::runtime_descriptor_message::ModelState {
		return model_state_;
	}

	auto RuntimeSession::ModelMessage() const -> const std::string & {
		return model_message_;
	}

	auto RuntimeSession::ConfigFd() const -> int {
		return config_ ? config_->Descriptor().Get() : -1;
	}

	auto RuntimeSession::ModelFd() const -> int {
		return Model() != nullptr ? Model()->Descriptor().Get() : -1;
	}

	auto ProductionRuntimeSessionOperations() -> RuntimeSessionOperations {
		auto operations = RuntimeSessionOperations::Create(
		    nullptr, OpenInProcessDependency, OpenThroughHelperDependency,
		    LoadRuntimeConfigDependency, EffectiveUidDependency);
		if (!operations.has_value()) {
			throw std::logic_error("Failed to create production runtime session operations");
		}
		return *operations;
	}

}  // namespace howdy::pam
