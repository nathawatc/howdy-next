#pragma once

#include "storage/user_model_location.hpp"
#include "storage/user_model_status.hpp"
#include "storage/user_model_types.hpp"
#include "support/scoped_fd.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include <sys/types.h>

namespace howdy::native {

	// The store's private state: its location and, only in stores built for tests, fault hooks.
	struct UserModelStoreConfig;
	class UserModelStore;

	namespace user_model_store_testing {
		struct Hooks;
		auto MakeUserModelStoreWithFaults(UserModelLocation location, Hooks hooks)
		    -> UserModelStore;
	}  // namespace user_model_store_testing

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

	class UserModelStore {
	public:
		explicit UserModelStore(UserModelLocation location);

		[[nodiscard]] static auto Production() -> UserModelStore;

		[[nodiscard]] auto OpenRuntimeDescriptor(const std::string &user) const
		    -> UserModelDescriptorResult;
		[[nodiscard]] auto ListEntries(const std::string &user, const std::string &expected_backend,
		                               const std::string &expected_model = {}) const
		    -> UserModelListResult;
		[[nodiscard]] auto InspectFile(const std::string &user) const -> UserModelInspectResult;
		[[nodiscard]] auto LoadModels(const std::string &user, const std::string &expected_backend,
		                              const std::string &expected_model = {}) const
		    -> UserModelLoadResult;
		[[nodiscard]] auto AppendEntry(const std::string       &user,
		                               const NewUserModelEntry &entry) const
		    -> UserModelMutationResult;
		[[nodiscard]] auto RemoveEntryIfMatches(const std::string               &user,
		                                        const UserModelEntryExpectation &expected) const
		    -> UserModelMutationResult;
		[[nodiscard]] auto
		ClearEntriesIfUnchanged(const std::string           &user,
		                        const UserModelFileSnapshot &expected_snapshot) const
		    -> UserModelMutationResult;

	private:
		friend auto user_model_store_testing::MakeUserModelStoreWithFaults(
		    UserModelLocation location, user_model_store_testing::Hooks hooks) -> UserModelStore;

		explicit UserModelStore(std::shared_ptr<const UserModelStoreConfig> config);

		std::shared_ptr<const UserModelStoreConfig> config_;
	};

	// Opens `user`'s model read-only for compare, with the readiness walk and descriptor checks;
	// the runtime descriptor opener (setuid helper, root PAM) uses this, not a store.
	[[nodiscard]] auto OpenUserModelDescriptor(const UserModelLocation &location,
	                                           const std::string       &user)
	    -> UserModelDescriptorResult;

}  // namespace howdy::native
