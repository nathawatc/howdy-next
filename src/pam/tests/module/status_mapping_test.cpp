#include "module/auth_eligibility.hpp"
#include "module/status_mapping.hpp"
#include "module/translation.hpp"
#include "pam_test/support/locale.hpp"
#include "protocol/compare_exit.hpp"
#include "support/process_status.hpp"
#include "test_support.hpp"

#include <array>
#include <clocale>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

#include <libintl.h>
#include <locale.h>
#include <signal.h>
#include <stdlib.h>

#include <sys/wait.h>

namespace {

	using howdy::test::Expect;

	auto MakeStatus(howdy::native::CompareExit exit_code) -> int {
		return howdy::native::EncodeWaitExitStatus(exit_code);
	}

	auto ExpectAuthenticationEligibilityMapping() -> bool {
		using howdy::pam::auth_eligibility::AuthenticationEligibility;
		using howdy::pam::auth_eligibility::AuthenticationEligibilityResult;

		struct MappingCase {
			const char               *name;
			AuthenticationEligibility eligibility;
			int                       pam_status;
		};

		const std::array cases = {
		    MappingCase{
		        .name        = "eligible",
		        .eligibility = AuthenticationEligibility::kEligible,
		        .pam_status  = PAM_SUCCESS,
		    },
		    MappingCase{
		        .name        = "disabled",
		        .eligibility = AuthenticationEligibility::kDisabled,
		        .pam_status  = PAM_AUTHINFO_UNAVAIL,
		    },
		    MappingCase{
		        .name        = "SSH session",
		        .eligibility = AuthenticationEligibility::kSshSession,
		        .pam_status  = PAM_AUTHINFO_UNAVAIL,
		    },
		    MappingCase{
		        .name        = "closed lid",
		        .eligibility = AuthenticationEligibility::kClosedLid,
		        .pam_status  = PAM_AUTHINFO_UNAVAIL,
		    },
		    MappingCase{
		        .name        = "invalid user",
		        .eligibility = AuthenticationEligibility::kInvalidUser,
		        .pam_status  = PAM_AUTHINFO_UNAVAIL,
		    },
		    MappingCase{
		        .name        = "missing model",
		        .eligibility = AuthenticationEligibility::kMissingModel,
		        .pam_status  = PAM_AUTHINFO_UNAVAIL,
		    },
		    MappingCase{
		        .name        = "invalid model storage",
		        .eligibility = AuthenticationEligibility::kInvalidModelStorage,
		        .pam_status  = PAM_AUTHINFO_UNAVAIL,
		    },
		    MappingCase{
		        .name        = "runtime error",
		        .eligibility = AuthenticationEligibility::kRuntimeError,
		        .pam_status  = PAM_AUTHINFO_UNAVAIL,
		    },
		};

		bool ok = true;
		for (const auto &test_case : cases) {
			const int actual = MapAuthenticationEligibility(
			    AuthenticationEligibilityResult{.status = test_case.eligibility});
			const std::string message = std::string(test_case.name) + ": expected PAM status " +
			                            std::to_string(test_case.pam_status) + ", got " +
			                            std::to_string(actual);
			ok &= Expect(actual == test_case.pam_status, message);
		}
		return ok;
	}

	auto TestStatusMapping(const std::string &host_domain) -> int {
		bool ok = ExpectAuthenticationEligibilityMapping();
		ok &= Expect(std::string(howdy::pam::Translate("Missing Howdy translation")) ==
		                 "Missing Howdy translation",
		             "missing Howdy translation returns source string");
		ok &= Expect(std::string(textdomain(nullptr)) == host_domain,
		             "explicit Howdy translation ignores host default domain");

		{
			const auto decision =
			    MapCompareWaitStatus(MakeStatus(howdy::native::CompareExit::kSuccess));
			ok &= Expect(decision.conversation_kind == ConversationKind::kNone,
			             "success has no conversation");
			ok &= Expect(decision.log_message == "Face verification succeeded",
			             "success log message");
		}

		{
			const auto decision =
			    MapCompareWaitStatus(MakeStatus(howdy::native::CompareExit::kNoFaceModel));
			ok &= Expect(decision.conversation_kind == ConversationKind::kNone,
			             "no-model has no conversation");
			ok &= Expect(decision.log_message ==
			                 "Face verification unavailable: no enrolled face model",
			             "no-model log message");
		}

		{
			const auto decision =
			    MapCompareWaitStatus(MakeStatus(howdy::native::CompareExit::kTimeoutReached));
			ok &= Expect(decision.conversation_kind == ConversationKind::kError,
			             "timeout returns error conversation");
			ok &= Expect(decision.conversation_message == "Face verification timed out",
			             "timeout message");
		}

		{
			const auto decision =
			    MapCompareWaitStatus(MakeStatus(howdy::native::CompareExit::kAbort));
			ok &= Expect(decision.conversation_kind == ConversationKind::kNone,
			             "abort has no conversation");
			ok &= Expect(decision.log_message == "Face verification aborted", "abort log message");
		}

		{
			const auto decision =
			    MapCompareWaitStatus(MakeStatus(howdy::native::CompareExit::kTooDark));
			ok &= Expect(decision.conversation_kind == ConversationKind::kError,
			             "too-dark returns error conversation");
			ok &= Expect(decision.conversation_message == "Camera image is too dark for detection",
			             "too-dark message");
			ok &= Expect(decision.log_message == "Face verification failed: camera image too dark",
			             "too-dark log message");
		}

		{
			const auto decision =
			    MapCompareWaitStatus(MakeStatus(howdy::native::CompareExit::kInvalidDevice));
			ok &= Expect(decision.conversation_kind == ConversationKind::kNone,
			             "invalid-device has no conversation");
			ok &= Expect(decision.log_message ==
			                 "Face verification failed: cannot open configured camera",
			             "invalid-device log message");
		}

		{
			const auto decision = MapCompareWaitStatus(howdy::native::EncodeWaitExitStatus(99));
			ok &= Expect(decision.conversation_kind == ConversationKind::kError,
			             "unknown exit returns error conversation");
			ok &= Expect(decision.conversation_message == "Unknown error: 99",
			             "unknown exit message");
			ok &= Expect(decision.log_message == "Face verification failed: unknown error (99)",
			             "unknown exit log");
		}

		{
			const auto decision = MapCompareWaitStatus(SIGTERM);
			ok &= Expect(decision.conversation_kind == ConversationKind::kNone,
			             "signal exit has no conversation");
			ok &= Expect(decision.log_message == "Child killed by signal Terminated",
			             "signal exit logs English signal description");
		}

		{
			const auto decision =
			    MapCompareWaitStatus(howdy::native::EncodeWaitSignalStatus(SIGRTMIN, false));
			ok &= Expect(decision.conversation_kind == ConversationKind::kNone,
			             "realtime signal exit has no conversation");
			ok &=
			    Expect(decision.log_message == "Child killed by signal " + std::to_string(SIGRTMIN),
				       "unknown signal falls back to signal number");
		}

		{
			const auto decision = MapCompareWaitStatus(W_STOPCODE(SIGSTOP));
			ok &= Expect(decision.conversation_kind == ConversationKind::kNone,
			             "stopped status has no conversation");
			ok &= Expect(decision.log_message.empty(), "stopped status has no misleading log");
		}

		{
			const auto decision = MapCompareWaitStatus(howdy::native::EncodeWaitExitStatus(127));
			ok &= Expect(decision.conversation_kind == ConversationKind::kError,
			             "helper execution-style failure reports controlled error");
		}

		ok &= Expect(BuildUnknownErrorMessage(42) == "Unknown error: 42",
		             "unknown error message is formatted");
		ok &= Expect(std::string(textdomain(nullptr)) == host_domain,
		             "Howdy message mapping preserves host default domain");

		return ok ? 0 : 1;
	}

	auto TestThaiTranslation(const std::string &host_domain) -> int {
		const auto catalog =
		    std::filesystem::path(HOWDY_TEST_LOCALEDIR) / "th/LC_MESSAGES/howdy.mo";
		std::error_code error;
		if (!Expect(std::filesystem::is_regular_file(catalog, error) &&
		                std::ifstream(catalog).peek() != std::char_traits<char>::eof(),
		            "read built Thai catalog") ||
		    !Expect(setenv("LANGUAGE", "th", 1) == 0, "set Thai LANGUAGE")) {
			return 1;
		}
		const char *selected = nullptr;
		if (const int status = howdy::test::SelectLocale({"th_TH.UTF-8", "th_TH.utf8", "th_TH"},
		                                                 LC_ALL_MASK, selected);
		    status != 0) {
			return status;
		}
		bool       ok = Expect(std::setlocale(LC_ALL, selected) != nullptr, "activate Thai locale");
		const auto translated =
		    MapCompareWaitStatus(MakeStatus(howdy::native::CompareExit::kTimeoutReached));
		ok &= Expect(translated.conversation_message == "การยืนยันใบหน้าหมดเวลา",
		             "Howdy message resolves from explicit Howdy domain");
		ok &= Expect(std::string(howdy::pam::Translate("Missing Howdy translation")) ==
		                 "Missing Howdy translation",
		             "missing catalog entry returns source string under translated locale");
		ok &= Expect(std::string(textdomain(nullptr)) == host_domain,
		             "translated Howdy message ignores host default domain");
		return ok ? 0 : 1;
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	const bool thai = argc == 2 && std::string_view(std::span(argv, 2U).back()) == "--thai";
	if (argc != 1 && !thai) {
		return 1;
	}
	bool              ok                  = true;
	const char       *initial_locale_ptr  = std::setlocale(LC_ALL, nullptr);
	const std::string initial_locale      = initial_locale_ptr == nullptr ? "" : initial_locale_ptr;
	const char       *initial_domain_ptr  = textdomain(nullptr);
	const std::string initial_domain      = initial_domain_ptr == nullptr ? "" : initial_domain_ptr;
	const char       *initial_binding_ptr = bindtextdomain(howdy::pam::kGettextDomain, nullptr);
	const std::string initial_binding = initial_binding_ptr == nullptr ? "" : initial_binding_ptr;
	const char       *initial_language_ptr = std::getenv("LANGUAGE");
	const bool        had_initial_language = initial_language_ptr != nullptr;
	const std::string initial_language     = had_initial_language ? initial_language_ptr : "";

	ok &= Expect(std::setlocale(LC_ALL, "C") != nullptr, "set C locale for status mapping test");
	ok &= Expect(!initial_locale.empty() && !initial_domain.empty() && !initial_binding.empty(),
	             "query initial gettext and locale state");
	const std::string host_domain = "pam-host-test-domain";
	ok &= Expect(textdomain(host_domain.c_str()) != nullptr &&
	                 bindtextdomain(howdy::pam::kGettextDomain, HOWDY_TEST_LOCALEDIR) != nullptr,
	             "configure host and Howdy gettext domains");
	if (!ok) {
		return 1;
	}

	const int status = thai ? TestThaiTranslation(host_domain) : TestStatusMapping(host_domain);
	if (had_initial_language) {
		ok &= Expect(setenv("LANGUAGE", initial_language.c_str(), 1) == 0, "restore LANGUAGE");
	} else {
		ok &= Expect(unsetenv("LANGUAGE") == 0, "unset LANGUAGE");
	}
	ok &= Expect(bindtextdomain(howdy::pam::kGettextDomain, initial_binding.c_str()) != nullptr,
	             "restore gettext binding");
	ok &= Expect(textdomain(initial_domain.c_str()) != nullptr, "restore host domain");
	ok &=
	    Expect(std::setlocale(LC_ALL, initial_locale.c_str()) != nullptr, "restore initial locale");

	return ok ? status : 1;
}
