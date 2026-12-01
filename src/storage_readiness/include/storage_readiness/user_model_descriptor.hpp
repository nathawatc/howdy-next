#pragma once

#include "base/user_names.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/verified_model_fd.hpp"
#include "support/scoped_fd.hpp"

#include <cstdint>
#include <expected>
#include <string>

namespace howdy::native {

	enum class UserModelDescriptorStatus : std::uint8_t {
		kReady,
		kMissing,
		kInvalidUser,
		kInvalidStorage,
	};

	struct UserModelDescriptorResult {
		UserModelDescriptorStatus status = UserModelDescriptorStatus::kInvalidStorage;
		// Open read-only and close-on-exec exactly when status is kReady.
		ScopedFd    fd;
		std::string error_message;
	};

	struct UserModelDescriptorError {
		UserModelDescriptorStatus status = UserModelDescriptorStatus::kInvalidStorage;
		std::string               error_message;
	};

	[[nodiscard]] auto OpenUserModelDescriptor(const UserModelLocation &location,
	                                           const ModelUserName     &user)
	    -> std::expected<VerifiedModelFd, UserModelDescriptorError>;

	[[nodiscard]] auto OpenUserModelDescriptor(const LegacyUserModelLocation &location,
	                                           const std::string             &user)
	    -> UserModelDescriptorResult;

}  // namespace howdy::native
