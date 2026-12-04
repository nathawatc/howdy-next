#include "support/passwd_lookup.hpp"

#include "passwd_lookup/internal.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include <pwd.h>

#include <sys/types.h>

namespace howdy::native {

	using passwd_lookup_detail::LookupPasswd;

	auto LookupPasswdByName(std::string_view name) -> std::optional<PasswdRecord> {
		if (name.empty() || name.contains('\0')) {
			return std::nullopt;
		}
		const std::string name_storage(name);
		return LookupPasswd([&name_storage](passwd *entry, char *buffer, std::size_t buffer_size,
		                                    passwd **result) -> int {
			return getpwnam_r(name_storage.c_str(), entry, buffer, buffer_size, result);
		});
	}

	auto LookupPasswdByUid(uid_t uid) -> std::optional<PasswdRecord> {
		return LookupPasswd(
		    [uid](passwd *entry, char *buffer, std::size_t buffer_size, passwd **result) -> int {
			    return getpwuid_r(uid, entry, buffer, buffer_size, result);
		    });
	}

}  // namespace howdy::native
