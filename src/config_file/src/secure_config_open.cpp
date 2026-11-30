#include "config_file/secure_config_open.hpp"

#include "config_file_testing/open_hooks.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"

#include <cerrno>
#include <filesystem>
#include <optional>
#include <utility>

#include <fcntl.h>

#include <sys/types.h>

namespace howdy::native {

	namespace config_file_testing {

		auto Current() -> AfterOpenBeforeRead & {
			static AfterOpenBeforeRead hook;
			return hook;
		}

		ScopedHooks::ScopedHooks(AfterOpenBeforeRead hook)
		    : previous_(std::move(Current())) {
			Current() = std::move(hook);
		}

		ScopedHooks::~ScopedHooks() {
			Current() = std::move(previous_);
		}

	}  // namespace config_file_testing

	namespace {

		auto OpenAndCheckConfig(const std::filesystem::path                  &config_path,
		                        const std::optional<uid_t>                    owner_uid,
		                        const file_security_internal::ValidationRoot &validation_root)
		    -> SecureConfigOpenResult {
			ScopedFd fd(open(config_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
			if (!fd.Valid()) {
				return {.fd = {}, .open_error = errno, .security = {}};
			}
			if (config_file_testing::Current()) {
				config_file_testing::Current()();
			}
			// The ancestors are checked after the open, so they vouch for the file it names.
			auto security = CheckSecureConfigFd(fd.Get(), config_path, owner_uid, validation_root);
			return {.fd = std::move(fd), .open_error = 0, .security = std::move(security)};
		}

	}  // namespace

	auto OpenSecureConfigForRead(const std::filesystem::path                  &config_path,
	                             const std::optional<uid_t>                    owner_uid,
	                             const file_security_internal::ValidationRoot &validation_root)
	    -> SecureConfigOpenResult {
		auto opened = OpenAndCheckConfig(config_path, owner_uid, validation_root);
		// Bounded: each look follows a write that replaced the config.
		for (int reopen = 0; reopen < kMaxConfigReopens && opened.fd.Valid() &&
		                     !opened.security.ok && ConfigFdWasReplaced(opened.fd.Get());
		     ++reopen) {
			opened = OpenAndCheckConfig(config_path, owner_uid, validation_root);
		}
		return opened;
	}

}  // namespace howdy::native
