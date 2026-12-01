#include "runtime_descriptors/runtime_descriptors.hpp"

#include "base/error_message.hpp"
#include "config_file/secure_config_open.hpp"
#include "protocol/runtime_descriptor_message.hpp"
#include "storage_readiness/user_model_descriptor.hpp"
#include "support/scoped_fd.hpp"

#include <string>
#include <utility>

namespace howdy::native::runtime_descriptors {

	namespace {

		using runtime_descriptor_message::ModelState;

		auto OpenConfig(const RuntimeDescriptorSources &sources, OpenedRuntimeDescriptors *opened)
		    -> bool {
			// The same open as every config reader. PAM re-checks the fd it receives, so a replace
			// after this check still fails that login closed: the reopens narrow the window, they
			// do not close it.
			auto config = OpenSecureConfigForRead(sources.config, sources.config_owner_uid,
			                                      sources.config_validation_root);
			if (!config.fd.Valid()) {
				opened->error_message = "Failed to open Config file: " + sources.config.string() +
				                        " (" + SystemErrorMessage(config.open_error) + ")" +
				                        ConfigAccessErrorHint(config.open_error);
				return false;
			}
			if (!config.security.ok) {
				opened->error_message = std::move(config.security.error_message);
				return false;
			}
			opened->config = std::move(config.fd);
			return true;
		}

		void OpenModel(const std::string &user, const RuntimeDescriptorSources &sources,
		               OpenedRuntimeDescriptors *opened) {
			auto result = OpenUserModelDescriptor(sources.user_models, user);
			switch (result.status) {
				case UserModelDescriptorStatus::kReady:
					opened->model_state = ModelState::kReady;
					opened->model       = std::move(result.fd);
					return;
				case UserModelDescriptorStatus::kMissing:
					opened->model_state = ModelState::kMissing;
					return;
				case UserModelDescriptorStatus::kInvalidUser:
					opened->model_state   = ModelState::kInvalidUser;
					opened->model_message = std::move(result.error_message);
					return;
				case UserModelDescriptorStatus::kInvalidStorage:
					opened->model_state   = ModelState::kInvalidStorage;
					opened->model_message = std::move(result.error_message);
					return;
			}
			// Fail closed on a status outside the enum.
			opened->model_state   = ModelState::kInvalidStorage;
			opened->model_message = std::move(result.error_message);
		}

	}  // namespace

	auto OpenRuntimeDescriptors(const std::string &user, const RuntimeDescriptorSources &sources)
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
