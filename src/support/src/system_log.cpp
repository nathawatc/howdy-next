#include "support/system_log.hpp"

#include "syscalls/internal.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <ranges>
#include <string_view>

#include <sys/syslog.h>

namespace howdy::native::system_log {

	void WriteAuthWarnings(const char *identifier, std::string_view text) noexcept {
		if (text.empty()) {
			return;
		}
		openlog(identifier, LOG_PID, LOG_AUTHPRIV);
		for (const auto line : std::views::split(text, '\n')) {
			if (!line.empty() && syscalls::ShouldAttemptWarning()) {
				const auto line_len = static_cast<int>(std::min(
				    line.size(), static_cast<std::size_t>(std::numeric_limits<int>::max())));
				syslog(LOG_WARNING, "%.*s", line_len, line.data());
			}
		}
		closelog();
	}

}  // namespace howdy::native::system_log
