#pragma once

#include "base/absolute_path.hpp"
#include "base/user_names.hpp"
#include "config_file/verified_config_fd.hpp"
#include "protocol/runtime_descriptor_message.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/verified_model_fd.hpp"
#include "support/file_security/validation_root.hpp"

#include <optional>
#include <string>

#include <sys/types.h>

namespace howdy::native::runtime_descriptors {

	struct RuntimeDescriptorSources {
		std::optional<AbsolutePath>            config;
		std::optional<UserModelLocation>       user_models;
		uid_t                                  config_owner_uid = 0;
		file_security_internal::ValidationRoot config_validation_root;
	};

	struct OpenedRuntimeDescriptors {
		// False when the config could not be opened securely; nothing else is then set.
		bool        ok = false;
		std::string error_message;

		std::optional<VerifiedConfigFd>        config;
		runtime_descriptor_message::ModelState model_state =
		    runtime_descriptor_message::ModelState::kInvalidStorage;
		// Open exactly when model_state is kReady.
		std::optional<VerifiedModelFd> model;
		// Why the model is not ready, for the log; empty when it is ready or simply missing.
		std::string model_message;
	};

	// Opens the runtime config and the user's model read-only and close-on-exec, with the same
	// checks the path loaders use: the config by path with O_NOFOLLOW and then its ancestors,
	// the model through the user-model store's readiness walk and descriptor validator. Shared by
	// the setuid helper's `open` and by a root PAM module, so both hand compare the same thing.
	auto OpenRuntimeDescriptors(const std::optional<ModelUserName> &user,
	                            const RuntimeDescriptorSources     &sources)
	    -> OpenedRuntimeDescriptors;

}  // namespace howdy::native::runtime_descriptors
