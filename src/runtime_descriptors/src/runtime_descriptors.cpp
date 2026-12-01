#include "runtime_descriptors/runtime_descriptors.hpp"

#include "base/user_names.hpp"
#include "config_file/secure_config_open.hpp"
#include "protocol/runtime_descriptor_message.hpp"
#include "storage_readiness/user_model_descriptor.hpp"

#include <optional>
#include <string>
#include <utility>

namespace howdy::native::runtime_descriptors {

	namespace {

		using runtime_descriptor_message::ModelState;

		auto OpenConfig(const RuntimeDescriptorSources &sources, OpenedRuntimeDescriptors *opened)
		    -> bool {
			if (!sources.config) {
				opened->error_message =
				    "Config file must be an absolute path without dot components";
				return false;
			}
			auto config = OpenSecureConfigForRead(*sources.config, sources.config_owner_uid,
			                                      sources.config_validation_root);
			if (!config) {
				opened->error_message = std::move(config.error().diagnostic.error_message);
				return false;
			}
			opened->config = std::move(*config);
			return true;
		}

		void OpenModel(const std::optional<ModelUserName> &user,
		               const RuntimeDescriptorSources &sources, OpenedRuntimeDescriptors *opened) {
			if (!user) {
				opened->model_state   = ModelState::kInvalidUser;
				opened->model_message = kInvalidUserNameMessage;
				return;
			}
			if (!sources.user_models) {
				opened->model_message =
				    "User-model directory must be an absolute path without dot components";
				return;
			}
			auto result = OpenUserModelDescriptor(*sources.user_models, *user);
			if (result) {
				opened->model_state = ModelState::kReady;
				opened->model       = std::move(*result);
				return;
			}
			switch (result.error().status) {
				case UserModelDescriptorStatus::kMissing:
					opened->model_state = ModelState::kMissing;
					return;
				case UserModelDescriptorStatus::kInvalidUser:
					opened->model_state = ModelState::kInvalidUser;
					break;
				case UserModelDescriptorStatus::kReady:
				case UserModelDescriptorStatus::kInvalidStorage:
					opened->model_state = ModelState::kInvalidStorage;
					break;
			}
			opened->model_message = std::move(result.error().error_message);
		}

	}  // namespace

	auto OpenRuntimeDescriptors(const std::optional<ModelUserName> &user,
	                            const RuntimeDescriptorSources     &sources)
	    -> OpenedRuntimeDescriptors {
		OpenedRuntimeDescriptors opened;
		if (!OpenConfig(sources, &opened)) {
			return opened;
		}
		OpenModel(user, sources, &opened);
		opened.ok = true;
		return opened;
	}

}  // namespace howdy::native::runtime_descriptors
