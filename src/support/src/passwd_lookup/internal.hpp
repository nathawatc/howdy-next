#pragma once

#include "support/passwd_lookup.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <optional>
#include <vector>

#include <pwd.h>

// The getpw*_r retry loop, private to support; its test drives it with fake lookups.
namespace howdy::native::passwd_lookup_detail {

	constexpr std::size_t kInitialBufferSize = 1024;
	constexpr std::size_t kMaximumBufferSize = std::size_t{1024} * 1024;

	template <typename Lookup> auto LookupPasswd(Lookup lookup) -> std::optional<PasswdRecord> {
		passwd            entry{};
		passwd           *result = nullptr;
		std::vector<char> buffer(kInitialBufferSize);
		while (true) {
			result          = nullptr;
			const int error = lookup(&entry, buffer.data(), buffer.size(), &result);
			if (error == 0) {
				break;
			}
			if (error != ERANGE || buffer.size() >= kMaximumBufferSize) {
				return std::nullopt;
			}
			buffer.resize(std::min(buffer.size() * 2, kMaximumBufferSize));
		}
		if (result == nullptr) {
			return std::nullopt;
		}
		return PasswdRecord{
		    .uid   = result->pw_uid,
		    .gid   = result->pw_gid,
		    .name  = result->pw_name != nullptr ? result->pw_name : "",
		    .home  = result->pw_dir != nullptr ? result->pw_dir : "",
		    .shell = result->pw_shell != nullptr ? result->pw_shell : "",
		};
	}

}  // namespace howdy::native::passwd_lookup_detail
