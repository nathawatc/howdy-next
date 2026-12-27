#include "pam_test/support/locale.hpp"
#include "runtime/message_locale.hpp"
#include "test_support.hpp"

#include <clocale>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

#include <langinfo.h>
#include <libintl.h>
#include <locale.h>
#include <stdlib.h>

namespace {

	using howdy::pam::ScopedMessageLocale;
	using howdy::test::Expect;
	using ScopedEnvironment = howdy::test::ScopedEnvironmentVariable;

	auto CurrentGlobalLocale() -> std::string {
		const char *locale = std::setlocale(LC_ALL, nullptr);
		return locale == nullptr ? std::string{} : std::string(locale);
	}

	auto CurrentTextDomain() -> std::string {
		const char *domain = textdomain(nullptr);
		return domain == nullptr ? std::string{} : std::string(domain);
	}

	auto LocaleCategoryName(locale_t locale, int category) -> std::string {
		return nl_langinfo_l(_NL_LOCALE_NAME(category), locale);
	}

	auto ExpectEnvironmentSelectedCategories(const char *selected_locale) -> bool {
		locale_t expected_locale =
		    newlocale(LC_MESSAGES_MASK | LC_CTYPE_MASK, selected_locale, nullptr);
		locale_t baseline_locale = newlocale(LC_ALL_MASK, "C", nullptr);
		if (expected_locale == nullptr || baseline_locale == nullptr) {
			if (expected_locale != nullptr) {
				freelocale(expected_locale);
			}
			if (baseline_locale != nullptr) {
				freelocale(baseline_locale);
			}
			return Expect(false, "create expected and baseline locales");
		}

		const locale_t previous_locale = uselocale(baseline_locale);
		bool           ok = Expect(previous_locale != nullptr, "activate baseline thread locale");
		ok &= Expect(setenv("LC_ALL", selected_locale, 1) == 0, "select environment locale");
		if (ok) {
			ScopedMessageLocale message_locale;
			const locale_t      active_locale = uselocale(nullptr);
			ok &= Expect(active_locale != nullptr && active_locale != LC_GLOBAL_LOCALE &&
			                 LocaleCategoryName(active_locale, LC_MESSAGES) ==
			                     LocaleCategoryName(expected_locale, LC_MESSAGES),
			             "locale guard applies environment-selected LC_MESSAGES");
			ok &= Expect(active_locale != nullptr && active_locale != LC_GLOBAL_LOCALE &&
			                 LocaleCategoryName(active_locale, LC_CTYPE) ==
			                     LocaleCategoryName(expected_locale, LC_CTYPE),
			             "locale guard applies environment-selected LC_CTYPE");
		}
		ok &= Expect(uselocale(nullptr) == baseline_locale,
		             "locale guard restores locale after category activation");
		freelocale(expected_locale);
		if (previous_locale != nullptr &&
		    !Expect(uselocale(previous_locale) != nullptr, "restore thread locale")) {
			return false;
		}
		freelocale(baseline_locale);
		return ok;
	}

}  // namespace

static_assert(!std::is_copy_constructible_v<ScopedMessageLocale>);
static_assert(!std::is_copy_assignable_v<ScopedMessageLocale>);

auto main(int argc, char **argv) -> int {
	if (argc != 1) {
		if (argc != 2 || std::string_view(std::span(argv, 2U).back()) != "--utf8") {
			return 1;
		}
		const char *selected = nullptr;
		if (const int status = howdy::test::SelectLocale(
		        {"C.UTF-8", "C.utf8"}, LC_MESSAGES_MASK | LC_CTYPE_MASK, selected);
		    status != 0) {
			return status;
		}
		return ExpectEnvironmentSelectedCategories(selected) ? 0 : 1;
	}
	bool ok = true;

	const locale_t    host_locale   = uselocale(nullptr);
	const std::string global_locale = CurrentGlobalLocale();
	const std::string text_domain   = CurrentTextDomain();
	{
		ScopedMessageLocale message_locale;
	}
	ok &= Expect(uselocale(nullptr) == host_locale, "normal scope restores host thread locale");
	ok &= Expect(CurrentGlobalLocale() == global_locale,
	             "normal scope leaves process-global locale unchanged");
	ok &= Expect(CurrentTextDomain() == text_domain,
	             "normal scope leaves host gettext domain unchanged");
	ok &= Expect(host_locale != nullptr && !global_locale.empty() && !text_domain.empty(),
	             "query initial host locale and text domain");

	bool threw = false;
	try {
		ScopedMessageLocale message_locale;
		throw std::runtime_error("message locale test");
	} catch (const std::runtime_error &) {
		threw = true;
	}
	ok &= Expect(threw, "message locale scope permits exception propagation");
	ok &= Expect(uselocale(nullptr) == host_locale,
	             "scope restores host thread locale after exception");

	{
		const ScopedEnvironment invalid_locale("LC_ALL");
		ok &= Expect(setenv("LC_ALL", "howdy-invalid-locale", 1) == 0, "set invalid locale");
		ScopedMessageLocale message_locale;
		ok &= Expect(uselocale(nullptr) == host_locale,
		             "failed locale setup leaves existing thread locale usable");
	}
	ok &= Expect(uselocale(nullptr) == host_locale,
	             "failed locale setup remains safe during destruction");
	ok &= Expect(CurrentGlobalLocale() == global_locale,
	             "failed locale setup leaves process-global locale unchanged");

	return ok ? 0 : 1;
}
