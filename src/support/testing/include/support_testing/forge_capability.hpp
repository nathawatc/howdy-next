#pragma once

#include "support/invoking_user.hpp"
#include "support/passwd_lookup.hpp"

#include <utility>

namespace howdy::native::support_testing {

	class InvokingUserTestAccess {
	public:
		[[nodiscard]] static auto ForgeForTest(PasswdRecord record) -> InvokingUser {
			return InvokingUser(std::move(record));
		}
	};

}  // namespace howdy::native::support_testing
