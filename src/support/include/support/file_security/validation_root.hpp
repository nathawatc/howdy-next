#pragma once

#include <filesystem>

namespace howdy::native::file_security_internal {

	// Empty selects the production policy: validate absolute paths from /.
	// A nonempty root is for callers that own a controlled fixture tree. The
	// root itself is checked; only ancestors above it are outside the boundary.
	struct ValidationRoot {
		std::filesystem::path path;
	};

}  // namespace howdy::native::file_security_internal
