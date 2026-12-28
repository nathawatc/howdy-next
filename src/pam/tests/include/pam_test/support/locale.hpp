#pragma once

#include "test_outcome.hpp"
#include "test_support.hpp"

#include <cerrno>
#include <initializer_list>
#include <string>

#include <locale.h>

namespace howdy::test {

	inline auto SelectLocale(std::initializer_list<const char *> candidates, int mask,
	                         const char *&selected) -> int {
		if (!Expect(candidates.size() != 0, "provide locale candidates")) {
			return 1;
		}
		for (const char *name : candidates) {
			errno                 = 0;
			const locale_t locale = newlocale(mask, name, nullptr);
			if (locale != nullptr) {
				freelocale(locale);
				selected = name;
				return 0;
			}
			const int error = errno;
			if (!Expect(error == ENOENT, std::string("cannot probe locale ") + name +
			                                 ": errno=" + std::to_string(error))) {
				return 1;
			}
		}
		return Skip(std::string(*candidates.begin()) + " locale is not generated").exit_code;
	}

}  // namespace howdy::test
