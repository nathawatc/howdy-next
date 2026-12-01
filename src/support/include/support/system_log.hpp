#pragma once

#include <string_view>

namespace howdy::native::system_log {

	// The identifier stays live until the process-wide syslog session closes.
	void WriteAuthWarnings(const char *identifier, std::string_view text) noexcept;

}  // namespace howdy::native::system_log
