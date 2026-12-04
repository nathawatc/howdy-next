#include "support/invoking_user_env.hpp"

#include "support/invoking_user.hpp"
#include "support/wayland_display.hpp"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

#include <stdlib.h>

namespace howdy::native {

	void SetUserEnvVar(const char *name, const std::string &value) {
		if (value.empty()) {
			unsetenv(name);
			return;
		}
		setenv(name, value.c_str(), 1);
	}

	void ResetInvokingUserEnvironment(const InvokingUser &invoking_user) {
		SetUserEnvVar("HOME", invoking_user.Home());
		SetUserEnvVar("LOGNAME", invoking_user.Name());
		SetUserEnvVar("USER", invoking_user.Name());
		SetUserEnvVar("SHELL", invoking_user.Shell());

		unsetenv("XDG_CONFIG_HOME");
		unsetenv("XDG_CACHE_HOME");
		unsetenv("XDG_DATA_HOME");
		unsetenv("XDG_STATE_HOME");
	}

	void PrepareInvokingUserGuiEnvironment(const InvokingUser &invoking_user) {
		unsetenv("WAYLAND_SOCKET");
		unsetenv(kXdgRuntimeDirEnvironmentVariable);
		unsetenv("DBUS_SESSION_BUS_ADDRESS");

		const auto runtime_dir =
		    std::filesystem::path("/run/user") / std::to_string(invoking_user.Uid());
		std::error_code ec;
		if (std::filesystem::is_directory(runtime_dir, ec) && !ec) {
			SetUserEnvVar(kXdgRuntimeDirEnvironmentVariable, runtime_dir.string());

			const auto session_bus = runtime_dir / "bus";
			ec.clear();
			if (std::filesystem::exists(session_bus, ec) && !ec) {
				SetUserEnvVar("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + session_bus.string());
			}

			const char *wayland_display = std::getenv(kWaylandDisplayEnvironmentVariable);
			if (wayland_display == nullptr || *wayland_display == '\0') {
				if (const auto display = FindWaylandDisplay(runtime_dir)) {
					SetUserEnvVar(kWaylandDisplayEnvironmentVariable, *display);
				}
			}
		}

		if (std::getenv("XAUTHORITY") == nullptr && !invoking_user.Home().empty()) {
			const auto xauthority = std::filesystem::path(invoking_user.Home()) / ".Xauthority";
			ec.clear();
			if (std::filesystem::is_regular_file(xauthority, ec) && !ec) {
				SetUserEnvVar("XAUTHORITY", xauthority.string());
			}
		}
	}

	void ResetInvokingUserGuiEnvironment(const InvokingUser &invoking_user) {
		ResetInvokingUserEnvironment(invoking_user);
		PrepareInvokingUserGuiEnvironment(invoking_user);
	}

}  // namespace howdy::native
