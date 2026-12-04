#pragma once

#include "support/invoking_user.hpp"

#include <string>

namespace howdy::native {
	inline constexpr auto kWaylandDisplayEnvironmentVariable = "WAYLAND_DISPLAY";
	inline constexpr auto kXdgRuntimeDirEnvironmentVariable  = "XDG_RUNTIME_DIR";

	// Sets `name` to `value`, or unsets it when `value` is empty.
	void SetUserEnvVar(const char *name, const std::string &value);
	// Points HOME, LOGNAME, USER and SHELL at `invoking_user` and drops the XDG base directories.
	void ResetInvokingUserEnvironment(const InvokingUser &invoking_user);
	// Rebuilds the session variables a GUI needs (XDG_RUNTIME_DIR, the session bus, Wayland,
	// XAUTHORITY) from `invoking_user`'s runtime directory and home.
	void PrepareInvokingUserGuiEnvironment(const InvokingUser &invoking_user);
	void ResetInvokingUserGuiEnvironment(const InvokingUser &invoking_user);

}  // namespace howdy::native
