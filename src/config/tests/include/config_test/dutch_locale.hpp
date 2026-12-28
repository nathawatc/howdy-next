#pragma once

#include "test_outcome.hpp"
#include "test_support.hpp"

#include <cerrno>
#include <clocale>
#include <string>
#include <string_view>

namespace howdy::test {

	inline auto RunWithDutchNumericLocale(const auto &check) -> int {
		const char *current = std::setlocale(LC_NUMERIC, nullptr);
		if (!Expect(current != nullptr, "query original numeric locale")) {
			return 1;
		}
		const std::string previous(current);
		errno = 0;
		if (std::setlocale(LC_NUMERIC, "nl_NL.UTF-8") == nullptr) {
			const int error = errno;
			if (error == ENOENT || error == 0) {
				return Skip("nl_NL.UTF-8 locale is not generated").exit_code;
			}
			Expect(false, "set Dutch numeric locale: errno " + std::to_string(error));
			return 1;
		}
		const auto *locale = std::localeconv();
		bool        ok     = Expect(locale != nullptr && locale->decimal_point != nullptr &&
		                                std::string_view(locale->decimal_point) == ",",
		                            "Dutch numeric locale uses a decimal comma");
		ok &= check("LC_NUMERIC=nl_NL.UTF-8");
		ok &= Expect(std::setlocale(LC_NUMERIC, previous.c_str()) != nullptr,
		             "restore original numeric locale");
		return ok ? 0 : 1;
	}

}  // namespace howdy::test
