#include "config_schema/runtime_config.hpp"
#include "module/auth_flow.hpp"
#include "pam_test/module/auth_flow_test_groups.hpp"
#include "pam_test/module/auth_flow_test_support.hpp"
#include "pam_test/support/locale.hpp"
#include "pam_testing/caller_thread.hpp"
#include "prompt/pam_conversation.hpp"
#include "protocol/compare_exit.hpp"
#include "support/process_status.hpp"
#include "test_support.hpp"

#include <csignal>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

#include <locale.h>
#include <signal.h>

#include <sys/wait.h>

namespace {

	struct AuthTokenOverrideState {
		bool        enabled = false;
		int         result  = PAM_BAD_ITEM;
		const void *token   = nullptr;
	};

	auto AuthTokenOverride() -> AuthTokenOverrideState & {
		static AuthTokenOverrideState state;
		return state;
	}

}  // namespace

extern "C" auto TestPamGetItem(const pam_handle_t *pamh, int item_type, const void **item)
    -> int __asm__("__wrap_pam_get_item");
extern "C" auto RealPamGetItem(const pam_handle_t *pamh, int item_type, const void **item)
    -> int __asm__("__real_pam_get_item");

auto TestPamGetItem(const pam_handle_t *pamh, int item_type, const void **item) -> int {
	const auto &override_state = AuthTokenOverride();
	if (override_state.enabled && item_type == PAM_AUTHTOK && pamh != nullptr && item != nullptr) {
		*item = override_state.token;
		return override_state.result;
	}
	return RealPamGetItem(pamh, item_type, item);
}

namespace howdy::test::auth_flow {

	ScopedAuthTokenItemOverride::ScopedAuthTokenItemOverride(int result, const void *token) noexcept
	    : previous_enabled_(AuthTokenOverride().enabled)
	    , previous_result_(AuthTokenOverride().result)
	    , previous_token_(AuthTokenOverride().token) {
		AuthTokenOverride().enabled = true;
		AuthTokenOverride().result  = result;
		AuthTokenOverride().token   = token;
	}

	ScopedAuthTokenItemOverride::~ScopedAuthTokenItemOverride() {
		AuthTokenOverride().enabled = previous_enabled_;
		AuthTokenOverride().result  = previous_result_;
		AuthTokenOverride().token   = previous_token_;
	}

}  // namespace howdy::test::auth_flow

namespace {
	using howdy::test::auth_flow::ConversationState;
	using howdy::test::auth_flow::EligibilityFlowFixture;
	using howdy::test::auth_flow::ScopedAuthTokenItemOverride;
	using howdy::test::auth_flow::ScopedPamHandle;
	using howdy::test::auth_flow::TestConversation;

	using howdy::test::Expect;

	auto ExpectConversationHelpers() -> bool {
		using howdy::pam::auth_flow::AuthTokenPresent;
		using howdy::pam::auth_flow::ConversationFn;
		using howdy::pam::auth_flow::SendConversationMessage;

		bool                 ok            = true;
		int                  direct_calls  = 0;
		int                  direct_type   = 0;
		int                  direct_result = PAM_CONV_ERR;
		std::string          direct_message;
		const ConversationFn direct_conversation =
		    [&](const howdy::pam::ConversationMessage &message) -> int {
			++direct_calls;
			direct_type    = message.style;
			direct_message = message.text;
			return direct_result;
		};
		SendConversationMessage(howdy::pam::testing::TestThread(), nullptr, direct_conversation,
		                        PAM_ERROR_MSG, "direct message");
		ok &= Expect(direct_calls == 1 && direct_type == PAM_ERROR_MSG &&
		                 direct_message == "direct message",
		             "message helper invokes conversation despite conversation failure");
		direct_result = PAM_SUCCESS;
		SendConversationMessage(howdy::pam::testing::TestThread(), nullptr, direct_conversation,
		                        PAM_TEXT_INFO, "successful message");
		ok &= Expect(direct_calls == 2 && direct_type == PAM_TEXT_INFO &&
		                 direct_message == "successful message",
		             "message helper invokes successful conversation");

		ConversationState     state;
		struct pam_conv const conversation{
		    .conv        = TestConversation,
		    .appdata_ptr = &state,
		};
		ScopedPamHandle pam_handle;
		ok &= Expect(pam_handle.Start(&conversation) == PAM_SUCCESS, "starts PAM handle");
		if (pam_handle.Get() == nullptr) {
			return false;
		}

		ok &= Expect(!AuthTokenPresent(howdy::pam::testing::TestThread(), nullptr),
		             "null PAM handle reports absent auth token");
		ok &= Expect(!AuthTokenPresent(howdy::pam::testing::TestThread(), pam_handle.Get()),
		             "missing auth token is absent");
		{
			const char                       *preset_token = "preset-token";
			const ScopedAuthTokenItemOverride present(PAM_SUCCESS, preset_token);
			ok &= Expect(AuthTokenPresent(howdy::pam::testing::TestThread(), pam_handle.Get()),
			             "present PAM_AUTHTOK is detected");
			ok &= Expect(!AuthTokenPresent(howdy::pam::testing::TestThread(), nullptr),
			             "null PAM handle still reports absent auth token under override");
		}
		{
			const ScopedAuthTokenItemOverride null_token(PAM_SUCCESS, nullptr);
			ok &= Expect(!AuthTokenPresent(howdy::pam::testing::TestThread(), pam_handle.Get()),
			             "PAM_SUCCESS with null PAM_AUTHTOK is absent");
		}
		{
			const char                       *stale_token = "stale-token";
			const ScopedAuthTokenItemOverride error_result(PAM_BAD_ITEM, stale_token);
			ok &= Expect(!AuthTokenPresent(howdy::pam::testing::TestThread(), pam_handle.Get()),
			             "non-PAM_SUCCESS pam_get_item fails closed even with non-null item");
		}

		return ok;
	}

	auto ExpectAuthenticationGuards() -> bool {
		EligibilityFlowFixture fixture;
		auto const             dependencies = MakeEligibilityFlowDependencies(&fixture);
		ConversationState      state;
		struct pam_conv const  conversation{
		    .conv        = TestConversation,
		    .appdata_ptr = &state,
		};
		bool ok = true;

		const auto identify = [&](pam_handle_t *handle) -> int {
			return howdy::pam::auth_flow::IdentifyWithDependencies(
			    howdy::pam::testing::TestThread(), handle, {}, true, dependencies);
		};
		ok &= Expect(identify(nullptr) == PAM_SYSTEM_ERR,
		             "null PAM handle maps username lookup failure to PAM_SYSTEM_ERR");

		ScopedPamHandle empty_user_handle;
		if (!Expect(empty_user_handle.Start(&conversation, "") == PAM_SUCCESS,
		            "guard test starts empty-user PAM handle")) {
			return false;
		}
		ok &= Expect(identify(empty_user_handle.Get()) == PAM_USER_UNKNOWN,
		             "empty PAM username maps to PAM_USER_UNKNOWN");

		for (const int retry_status : {PAM_CONV_ERR, PAM_SUCCESS}) {
			ScopedPamHandle prompted;
			if (!Expect(prompted.Start(&conversation, nullptr) == PAM_SUCCESS,
			            "start PAM without a preset username")) {
				return false;
			}
			fixture = {};
			state   = {.result = PAM_CONV_AGAIN};
			ok &= Expect(identify(prompted.Get()) == PAM_INCOMPLETE,
			             "a deferred username prompt requests an authentication retry");
			ok &= Expect(fixture.eligibility.model_calls == 0 && fixture.prompt.spawn_calls == 0,
			             "no runtime files or compare process before the username is available");

			state.result = retry_status;
			if (retry_status == PAM_SUCCESS) {
				state.response_mode = howdy::test::auth_flow::ResponseMode::kSecret;
			}
			ok &= Expect(identify(prompted.Get()) == retry_status,
			             "a resumed username prompt preserves success or conversation failure");
			ok &= Expect(fixture.prompt.spawn_calls == (retry_status == PAM_SUCCESS ? 1 : 0),
			             "only a successful username retry starts comparison");
		}
		return ok;
	}

	auto ExpectStatusHelpers() -> bool {
		using howdy::pam::auth_flow::ConversationFn;
		using howdy::pam::auth_flow::HowdyError;
		using howdy::pam::auth_flow::HowdyStatus;

		bool                 ok            = true;
		int                  calls         = 0;
		int                  last_msg_type = 0;
		std::string          last_message;
		const ConversationFn conversation =
		    [&](const howdy::pam::ConversationMessage &message) -> int {
			++calls;
			last_msg_type = message.style;
			last_message  = message.text;
			return PAM_SUCCESS;
		};

		const auto make_status = [](howdy::native::CompareExit exit_code) -> int {
			return howdy::native::EncodeWaitExitStatus(exit_code);
		};

		ok &= Expect(HowdyError(howdy::pam::testing::TestThread(), nullptr,
		                        make_status(howdy::native::CompareExit::kTimeoutReached),
		                        conversation) == PAM_AUTH_ERR,
		             "timeout status fails closed");
		ok &= Expect(calls == 1 && last_msg_type == PAM_ERROR_MSG &&
		                 last_message == "Face verification timed out",
		             "timeout status sends error conversation");

		calls = 0;
		ok &= Expect(HowdyError(howdy::pam::testing::TestThread(), nullptr,
		                        make_status(howdy::native::CompareExit::kNoFaceModel),
		                        conversation) == PAM_AUTH_ERR,
		             "no-model status fails closed");
		ok &= Expect(calls == 0, "no-model status sends no conversation");
		ok &= Expect(HowdyError(howdy::pam::testing::TestThread(), nullptr, SIGTERM,
		                        conversation) == PAM_AUTH_ERR,
		             "signaled status fails closed");
		ok &= Expect(calls == 0, "signaled status sends no conversation");
		ok &= Expect(HowdyError(howdy::pam::testing::TestThread(), nullptr, W_STOPCODE(SIGSTOP),
		                        conversation) == PAM_AUTH_ERR,
		             "stopped status fails closed");
		ok &= Expect(calls == 0, "stopped status sends no conversation");

		howdy::native::RuntimeConfig confirmation_config;
		confirmation_config.core.no_confirmation = false;

		calls                = 0;
		std::string username = "alice";
		ok &= Expect(HowdyStatus(howdy::pam::testing::TestThread(), nullptr, username.data(),
		                         EXIT_SUCCESS, confirmation_config, conversation) == PAM_SUCCESS,
		             "successful status approves login");
		ok &= Expect(calls == 1 && last_msg_type == PAM_TEXT_INFO &&
		                 last_message == "Face matched user alice",
		             "successful status sends enabled confirmation");

		howdy::native::RuntimeConfig quiet_config;
		quiet_config.core.no_confirmation = true;

		calls = 0;
		ok &= Expect(HowdyStatus(howdy::pam::testing::TestThread(), nullptr, username.data(),
		                         EXIT_SUCCESS, quiet_config, conversation) == PAM_SUCCESS,
		             "quiet successful status approves login");
		ok &= Expect(calls == 0, "quiet successful status sends no confirmation");

		ok &= Expect(HowdyStatus(howdy::pam::testing::TestThread(), nullptr, username.data(),
		                         make_status(howdy::native::CompareExit::kTooDark), quiet_config,
		                         conversation) == PAM_AUTH_ERR,
		             "failed status delegates to error handling");
		ok &= Expect(calls == 1 && last_msg_type == PAM_ERROR_MSG &&
		                 last_message == "Camera image is too dark for detection",
		             "failed status sends mapped error conversation");

		return ok;
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	if (argc != 1) {
		if (argc != 2 || std::string_view(std::span(argv, 2U).back()) != "--utf8") {
			return 1;
		}
		const char *locale = nullptr;
		if (const int status =
		        howdy::test::SelectLocale({"C.UTF-8", "C.utf8"}, LC_ALL_MASK, locale);
		    status != 0) {
			return status;
		}
		return ExpectAuthenticationPreservesHostLocaleState(locale) ? 0 : 1;
	}
	bool ok = true;

	ok &= ExpectConversationHelpers();
	ok &= ExpectStatusHelpers();
	ok &= ExpectAuthenticationGuards();
	ok &= RunAuthFlowIntegrationTests();

	return ok ? 0 : 1;
}
