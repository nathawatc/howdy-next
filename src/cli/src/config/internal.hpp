#pragma once

#include "config/edit_session.hpp"
#include "support/invoking_user.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace howdy::native::config_internal {

	[[nodiscard]] auto RunEditor(const std::string  &editor_preference,
	                             const AbsolutePath &temp_path,
	                             const std::optional<howdy::native::InvokingUser> &invoking_user)
	    -> EditorRunResult;

}  // namespace howdy::native::config_internal
