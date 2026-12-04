#include "base/absolute_path.hpp"
#include "config/edit_session.hpp"
#include "internal.hpp"
#include "support/child_process.hpp"
#include "support/invoking_user.hpp"

#include <optional>
#include <string>

namespace howdy::native::config_internal {

	auto RunEditor(const std::string &editor_preference, const AbsolutePath &temp_path,
	               const std::optional<InvokingUser> &invoking_user) -> EditorRunResult {
		const auto result = RunForegroundEditor(
		    {
		        .preference = editor_preference,
		        .fallbacks  = kFallbackEditors,
		        .edit_path  = temp_path,
		    },
		    invoking_user);
		switch (result.status) {
			case ChildStatus::kInvalidRequest:
			case ChildStatus::kSpawnFailed:
				return EditorRunResult::kLaunchFailed;
			case ChildStatus::kUnavailable:
				return EditorRunResult::kUnavailable;
			case ChildStatus::kExited:
				return result.code == 0 ? EditorRunResult::kSucceeded
				                        : EditorRunResult::kExitedWithError;
			case ChildStatus::kSignalled:
				return EditorRunResult::kKilledBySignal;
			case ChildStatus::kStatusLost:
				return EditorRunResult::kResultLost;
		}
		return EditorRunResult::kResultLost;
	}

}  // namespace howdy::native::config_internal
