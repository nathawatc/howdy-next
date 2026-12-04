#pragma once

#include "command_catalog/command_invocation.hpp"
#include "storage/user_model_store.hpp"
#include "storage_readiness/user_model_types.hpp"

#include <string>

namespace howdy::native::remove_internal {

	using ListUserModelEntriesFn = howdy::native::UserModelListResult (*)(void *context,
	                                                                      const std::string &user);

	using RemoveUserModelEntryIfMatchesFn = howdy::native::UserModelMutationResult (*)(
	    void *context, const std::string &user,
	    const howdy::native::UserModelEntryExpectation &expected);

	struct RemoveDependencies {
		void                           *context                            = nullptr;
		ListUserModelEntriesFn          list_user_model_entries            = nullptr;
		RemoveUserModelEntryIfMatchesFn remove_user_model_entry_if_matches = nullptr;
	};

	// Binds every dependency to `store`, which must outlive the returned dependencies.
	[[nodiscard]] auto StoreDependencies(howdy::native::UserModelStore &store)
	    -> RemoveDependencies;

	auto RemoveMainWithDependencies(const CommandInvocation  &invocation,
	                                const RemoveDependencies &dependencies) -> int;

}  // namespace howdy::native::remove_internal
