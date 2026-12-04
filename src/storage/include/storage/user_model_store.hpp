#pragma once

#include "base/user_names.hpp"
#include "storage_readiness/user_model_descriptor.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"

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

	class UserModelStore {
	public:
		explicit UserModelStore(UserModelLocation location);

		[[nodiscard]] static auto Production() -> UserModelStore;

		[[nodiscard]] auto OpenRuntimeDescriptor(const ModelUserName &user) const
		    -> UserModelDescriptorResult;
		[[nodiscard]] auto ListEntries(const ModelUserName &user,
		                               const std::string   &expected_backend,
		                               const std::string   &expected_model = {}) const
		    -> UserModelListResult;
		[[nodiscard]] auto InspectFile(const ModelUserName &user) const -> UserModelInspectResult;
		[[nodiscard]] auto LoadModels(const ModelUserName &user,
		                              const std::string   &expected_backend,
		                              const std::string   &expected_model = {}) const
		    -> UserModelLoadResult;
		[[nodiscard]] auto AppendEntry(const ModelUserName     &user,
		                               const NewUserModelEntry &entry) const
		    -> UserModelMutationResult;
		[[nodiscard]] auto RemoveEntryIfMatches(const ModelUserName             &user,
		                                        const UserModelEntryExpectation &expected) const
		    -> UserModelMutationResult;
		[[nodiscard]] auto
		ClearEntriesIfUnchanged(const ModelUserName         &user,
		                        const UserModelFileSnapshot &expected_snapshot) const
		    -> UserModelMutationResult;

	private:
		friend auto user_model_store_testing::MakeUserModelStoreWithFaults(
		    UserModelLocation location, user_model_store_testing::Hooks hooks) -> UserModelStore;

		explicit UserModelStore(std::shared_ptr<const UserModelStoreConfig> config);

		std::shared_ptr<const UserModelStoreConfig> config_;
	};

}  // namespace howdy::native
