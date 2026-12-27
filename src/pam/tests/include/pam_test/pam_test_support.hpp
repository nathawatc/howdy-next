#pragma once

// clang-format off
// Unused here. Includers that name pid_t or ssize_t rely on <sys/types.h> declaring them first:
// glibc declares each typedef in whichever header comes first, and misc-include-cleaner attributes
// it there. Including <sys/types.h> in those tests is not enough, because their standard headers
// come earlier and can declare pid_t or ssize_t via <sched.h>/<stdio.h>.
#include <sys/types.h>  // IWYU pragma: keep
// clang-format on

#include <cstdio>
#include <cstdlib>

#include <security/pam_appl.h>

struct pam_handle {};

namespace howdy::test {

	inline auto PamStartForTest(const char *service, const char *username,
	                            const struct pam_conv *conversation, pam_handle_t **handle) -> int {
#ifdef HOWDY_PAM_TEST_CONFDIR
		// src/pam/tests/confdir holds only an empty "other" service, which Linux-PAM uses for every
		// service name without its own file, so these tests never read /etc/pam.d.
		const int status =
		    pam_start_confdir(service, username, conversation, HOWDY_PAM_TEST_CONFDIR, handle);
#else
		// Without pam_start_confdir, service names resolve against the host's /etc/pam.d.
		const int status = pam_start(service, username, conversation, handle);
#endif
		return status == PAM_SUCCESS && (handle == nullptr || *handle == nullptr) ? PAM_SYSTEM_ERR
		                                                                          : status;
	}

	inline void PamEndForTest(pam_handle_t *handle, int status) noexcept {
		if (handle != nullptr && pam_end(handle, status) != PAM_SUCCESS) {
			(void)std::fputs("FAIL: pam_end failed to close the test transaction\n", stderr);
			std::abort();
		}
	}

	// Returns a valid Linux-PAM handle so code paths that pass it to pam_syslog() never read past
	// a synthetic stub struct.
	inline auto OpaquePamHandleForTest() noexcept -> pam_handle_t * {
		class SharedHandle {
		public:
			SharedHandle() noexcept {
				static constexpr struct pam_conv kNullConv{.conv = nullptr, .appdata_ptr = nullptr};
				const int status = PamStartForTest("howdy-test", "nobody", &kNullConv, &handle_);
				if (status != PAM_SUCCESS || handle_ == nullptr) {
					(void)std::fprintf(
					    stderr,
					    "FATAL: OpaquePamHandleForTest() failed to initialize PAM handle "
					    "(status=%d)\n",
					    status);
					std::abort();
				}
			}

			~SharedHandle() noexcept {
				PamEndForTest(handle_, PAM_SUCCESS);
			}

			SharedHandle(const SharedHandle &)                     = delete;
			auto operator=(const SharedHandle &) -> SharedHandle & = delete;
			SharedHandle(SharedHandle &&)                          = delete;
			auto operator=(SharedHandle &&) -> SharedHandle &      = delete;

			[[nodiscard]] auto Get() const noexcept -> pam_handle_t * {
				return handle_;
			}

		private:
			pam_handle_t *handle_ = nullptr;
		};

		static const SharedHandle kShared;
		return kShared.Get();
	}

	inline auto PamResponseSentinelForTest() noexcept -> pam_response * {
		static thread_local pam_response sentinel{};
		return &sentinel;
	}

}  // namespace howdy::test
