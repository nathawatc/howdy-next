#pragma once

#include "base/user_names.hpp"
#include "storage_readiness/user_model_status.hpp"

#include <string_view>
#include <type_traits>

namespace howdy::native {

	template <typename Operation>
	auto WithModelUser(std::string_view user, Operation operation)
	    -> std::invoke_result_t<Operation, const ModelUserName &> {
		const auto name = ModelUserName::Parse(user);
		if (!name) {
			return {
			    .status        = UserModelStatus::kInvalidUser,
			    .error_message = kInvalidUserNameMessage,
			};
		}
		return operation(*name);
	}

}  // namespace howdy::native
