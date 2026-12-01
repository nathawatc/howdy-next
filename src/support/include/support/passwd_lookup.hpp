#pragma once

#include <optional>
#include <string>
#include <string_view>

#include <sys/types.h>

namespace howdy::native {

	struct PasswdRecord {
		uid_t       uid = 0;
		gid_t       gid = 0;
		std::string name;
		std::string home;
		std::string shell;
	};

	// getpwnam_r/getpwuid_r with a growing buffer; nullopt when there is no such entry or the
	// lookup fails. A name that is empty or holds a NUL never matches.
	[[nodiscard]] auto LookupPasswdByName(std::string_view name) -> std::optional<PasswdRecord>;
	[[nodiscard]] auto LookupPasswdByUid(uid_t uid) -> std::optional<PasswdRecord>;

}  // namespace howdy::native
