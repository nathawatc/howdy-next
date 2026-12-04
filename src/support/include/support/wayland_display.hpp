#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace howdy::native {

	// The one wayland-<n> socket in `runtime_dir`; nullopt when there is none or more than one.
	[[nodiscard]] auto FindWaylandDisplay(const std::filesystem::path &runtime_dir)
	    -> std::optional<std::string>;

}  // namespace howdy::native
