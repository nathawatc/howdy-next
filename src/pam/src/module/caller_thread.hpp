#pragma once

#include "base/best_effort.hpp"

#include <format>
#include <thread>
#include <utility>

#include <security/pam_appl.h>
#include <security/pam_ext.h>

namespace howdy::pam {

	struct EntrypointDependencies;
	struct PamModuleArguments;

	namespace testing {
		struct CallerThreadAccess;
	}  // namespace testing

	class CallerThreadToken final {
	public:
		~CallerThreadToken()                                             = default;
		CallerThreadToken(const CallerThreadToken &)                     = delete;
		auto operator=(const CallerThreadToken &) -> CallerThreadToken & = delete;
		CallerThreadToken(CallerThreadToken &&)                          = delete;
		auto operator=(CallerThreadToken &&) -> CallerThreadToken &      = delete;

		[[nodiscard]] auto Check() const noexcept -> bool {
			return caller_ == std::this_thread::get_id();
		}

	private:
		CallerThreadToken() noexcept = default;

		friend struct testing::CallerThreadAccess;
		friend auto RunAuthenticationEntrypoint(pam_handle_t *pamh, PamModuleArguments arguments,
		                                        bool                          request_auth_token,
		                                        const EntrypointDependencies &dependencies) noexcept
		    -> int;

		std::thread::id caller_ = std::this_thread::get_id();
	};

	inline void PamLog(const CallerThreadToken &token, pam_handle_t *pamh, int level,
	                   const char *message) noexcept {
		if (token.Check()) {
			pam_syslog(pamh, level, "%s", message);
		}
	}

	template <typename... Args>
	void PamLog(const CallerThreadToken &token, pam_handle_t *pamh, int level,
	            std::format_string<Args...> format, Args &&...args) noexcept {
		if (!token.Check()) {
			return;
		}
		if (native::TryBestEffortNoexcept([&] -> void {
			    pam_syslog(pamh, level, "%s",
				           std::format(format, std::forward<Args>(args)...).c_str());
		    }) == native::BestEffortStatus::kThrew) {
			pam_syslog(pamh, level, "Failed to format Howdy diagnostic");
		}
	}

}  // namespace howdy::pam
