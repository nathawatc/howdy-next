#include "pam_test/pam_test_support.hpp"
#include "pam_testing/caller_thread.hpp"
#include "prompt/pam_conversation.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>

#include <string.h>

#include <security/pam_ext.h>

#include <sys/syslog.h>

namespace {

	struct PamGetItemState {
		pam_handle_t *handle    = nullptr;
		int           result    = PAM_SUCCESS;
		int           item_type = 0;
		const void   *item      = nullptr;
		int           calls     = 0;
	};

	struct ConversationCleanupState {
		struct pam_response *responses      = nullptr;
		const char          *secret         = nullptr;
		int                  response_frees = 0;
		int                  secret_frees   = 0;
		bool                 secret_zeroed  = false;
	};

	struct PamLogState {
		const pam_handle_t *handle   = nullptr;
		int                 priority = 0;
		int                 calls    = 0;
		std::string         message;
	};

	auto PamGetItemStateSlot() -> PamGetItemState *& {
		static PamGetItemState *state = nullptr;
		return state;
	}

	auto ConversationCleanupStateSlot() -> ConversationCleanupState *& {
		static ConversationCleanupState *state = nullptr;
		return state;
	}

	auto PamLogStateSlot() -> PamLogState *& {
		static PamLogState *state = nullptr;
		return state;
	}

	// glibc uses an array on x86-64 and a struct on AArch64.
	template <typename List>
	auto VariadicArgument(List &args)
	    -> std::conditional_t<std::is_array_v<List>, std::decay_t<List>, List &> {
		if constexpr (std::is_array_v<List>) {
			return static_cast<std::decay_t<List>>(args);
		} else {
			return args;
		}
	}

}  // namespace

extern "C" void pam_syslog(const pam_handle_t *pamh, int priority, const char *fmt, ...) {
	if (PamLogStateSlot() == nullptr) {
		return;
	}
	auto &state    = *PamLogStateSlot();
	state.handle   = pamh;
	state.priority = priority;
	++state.calls;
	std::va_list args;
	va_start(VariadicArgument(args), fmt);
	state.message =
	    std::string_view(fmt) == "%s" ? va_arg(VariadicArgument(args), const char *) : fmt;
	va_end(VariadicArgument(args));
}

extern "C" auto pam_get_item(const pam_handle_t *pamh, int item_type, const void **item) -> int {
	if (PamGetItemStateSlot() == nullptr || pamh != PamGetItemStateSlot()->handle) {
		return PAM_SYSTEM_ERR;
	}
	++PamGetItemStateSlot()->calls;
	PamGetItemStateSlot()->item_type = item_type;
	if (item != nullptr) {
		*item = PamGetItemStateSlot()->item;
	}
	return PamGetItemStateSlot()->result;
}

extern "C" void FreeThroughLibc(void *allocation) __asm__("__real_free");
extern "C" void ObserveConversationFree(void *allocation) __asm__("__wrap_free");

void ObserveConversationFree(void *allocation) {
	if (auto *cleanup = ConversationCleanupStateSlot();
	    cleanup != nullptr && allocation != nullptr) {
		if (allocation == cleanup->secret) {
			++cleanup->secret_frees;
			constexpr auto secret_length = std::string_view("adapter-secret").size();
			const auto     bytes         = std::span(cleanup->secret, secret_length);
			cleanup->secret_zeroed       = std::ranges::all_of(bytes, [](char value) -> bool {
				return value == 0;
			});
		}
		if (allocation == cleanup->responses) {
			++cleanup->response_frees;
		}
	}
	FreeThroughLibc(allocation);
}

namespace {

	using howdy::pam::ConversationMessage;
	using howdy::pam::PamConversation;
	using howdy::test::Expect;

	enum class ResponseMode : std::uint8_t {
		kNone,
		kOne,
		kThrowAfterAllocation,
	};

	struct ConversationState {
		int                  result        = PAM_SUCCESS;
		int                  calls         = 0;
		int                  message_count = 0;
		int                  message_style = 0;
		std::string          message_text;
		void                *observed_appdata_ptr   = nullptr;
		ResponseMode         response_mode          = ResponseMode::kNone;
		bool                 response_was_allocated = false;
		struct pam_response *allocated_responses    = nullptr;
	};

	auto TestConversation(int num_msg, const struct pam_message **messages,
	                      struct pam_response **responses, void *appdata_ptr) -> int {
		auto *state = static_cast<ConversationState *>(appdata_ptr);
		if (state == nullptr || messages == nullptr || responses == nullptr || num_msg != 1) {
			return PAM_CONV_ERR;
		}
		const auto *message = std::span(messages, std::size_t{1}).front();
		if (message == nullptr) {
			return PAM_CONV_ERR;
		}

		++state->calls;
		state->message_count        = num_msg;
		state->message_style        = message->msg_style;
		state->message_text         = message->msg == nullptr ? "" : message->msg;
		state->observed_appdata_ptr = appdata_ptr;
		*responses                  = nullptr;

		if (state->response_mode != ResponseMode::kNone) {
			*responses = static_cast<struct pam_response *>(calloc(1, sizeof(struct pam_response)));
			if (*responses == nullptr) {
				return PAM_BUF_ERR;
			}

			(*responses)->resp = strdup("adapter-secret");
			if ((*responses)->resp == nullptr) {
				free(*responses);
				*responses = nullptr;
				return PAM_BUF_ERR;
			}
			state->response_was_allocated = true;
			state->allocated_responses    = *responses;
			if (auto *cleanup = ConversationCleanupStateSlot()) {
				cleanup->responses = *responses;
				cleanup->secret    = (*responses)->resp;
			}
			if (state->response_mode == ResponseMode::kThrowAfterAllocation) {
				throw std::runtime_error("conversation callback failure");
			}
		}

		return state->result;
	}

	auto ExpectAcquireValidation() -> bool {
		bool                  ok = true;
		PamConversation       conversation;
		ConversationState     state;
		struct pam_handle     pam_handle;
		const struct pam_conv original{.conv = TestConversation, .appdata_ptr = &state};
		PamGetItemState       get_item_state{.handle = &pam_handle};
		PamLogState           log_state;
		PamGetItemStateSlot() = &get_item_state;
		PamLogStateSlot()     = &log_state;

		ok &= Expect(PamConversation::Acquire(howdy::pam::testing::TestThread(), nullptr,
		                                      &conversation) == PAM_SYSTEM_ERR,
		             "null PAM handle fails acquisition");
		ok &= Expect(PamConversation::Acquire(howdy::pam::testing::TestThread(), &pam_handle,
		                                      nullptr) == PAM_SYSTEM_ERR,
		             "null output fails acquisition");

		get_item_state.result = PAM_SYSTEM_ERR;
		ok &= Expect(PamConversation::Acquire(howdy::pam::testing::TestThread(), &pam_handle,
		                                      &conversation) == PAM_SYSTEM_ERR,
		             "pam_get_item failure propagates status");
		ok &= Expect(get_item_state.calls == 1 && get_item_state.item_type == PAM_CONV,
		             "acquisition requests PAM_CONV");

		get_item_state.result = PAM_SUCCESS;
		get_item_state.item   = nullptr;
		ok &= Expect(PamConversation::Acquire(howdy::pam::testing::TestThread(), &pam_handle,
		                                      &conversation) == PAM_SYSTEM_ERR,
		             "null PAM conversation item fails acquisition");

		const struct pam_conv unavailable{.conv = nullptr, .appdata_ptr = &state};
		get_item_state.item = &unavailable;
		ok &= Expect(PamConversation::Acquire(howdy::pam::testing::TestThread(), &pam_handle,
		                                      &conversation) == PAM_SYSTEM_ERR,
		             "null PAM conversation callback fails acquisition");

		get_item_state.item = &original;
		ok &= Expect(PamConversation::Acquire(howdy::pam::testing::TestThread(), &pam_handle,
		                                      &conversation) == PAM_SUCCESS,
		             "acquires valid PAM conversation");
		ok &= Expect(log_state.calls == 5 && log_state.handle == &pam_handle &&
		                 log_state.priority == LOG_ERR &&
		                 log_state.message == "PAM conversation is not available",
		             "acquisition failures use PAM logging with original severity and handle");
		PamLogStateSlot() = nullptr;
		return ok;
	}

	auto ExpectWrongThreadRefusal() -> bool {
		PamConversation       conversation;
		ConversationState     state;
		struct pam_handle     pam_handle;
		const struct pam_conv original{.conv = TestConversation, .appdata_ptr = &state};
		PamGetItemState       get_item_state{.handle = &pam_handle, .item = &original};
		PamGetItemStateSlot()   = &get_item_state;
		const auto     &token   = howdy::pam::testing::TestThread();
		const int       setup   = PamConversation::Acquire(token, &pam_handle, &conversation);
		int             acquire = PAM_SUCCESS;
		int             send    = PAM_SUCCESS;
		PamConversation uninitialized;
		std::jthread    worker([&] -> void {
			acquire = PamConversation::Acquire(token, &pam_handle, &uninitialized);
			send    = conversation.Send(token, {.style = PAM_TEXT_INFO, .text = "wrong thread"});
		});
		worker.join();
		PamGetItemStateSlot() = nullptr;
		return Expect(setup == PAM_SUCCESS && acquire == PAM_SYSTEM_ERR && send == PAM_SYSTEM_ERR &&
		                  get_item_state.calls == 1 && state.calls == 0,
		              "foreign thread cannot query PAM or invoke an acquired conversation");
	}

	auto ExpectThrowingCallbackCleanup() -> bool {
		bool                     ok = true;
		ConversationState        state{.response_mode = ResponseMode::kThrowAfterAllocation};
		ConversationCleanupState cleanup;
		struct pam_handle        pam_handle;
		const struct pam_conv    original{.conv = TestConversation, .appdata_ptr = &state};
		PamGetItemState          get_item_state{.handle = &pam_handle, .item = &original};
		PamGetItemStateSlot()          = &get_item_state;
		ConversationCleanupStateSlot() = &cleanup;

		PamConversation conversation;
		ok &= Expect(PamConversation::Acquire(howdy::pam::testing::TestThread(), &pam_handle,
		                                      &conversation) == PAM_SUCCESS,
		             "throw test acquires PAM conversation");
		const ConversationMessage message{.style = PAM_PROMPT_ECHO_OFF, .text = "throwing prompt"};
		bool                      exception_escaped = false;
		int                       send_result       = PAM_SUCCESS;
		try {
			send_result = conversation.Send(howdy::pam::testing::TestThread(), message);
		} catch (...) {
			exception_escaped = true;
		}
		ok &= Expect(!exception_escaped, "callback exception does not escape send");
		ok &= Expect(send_result == PAM_CONV_ERR, "throwing callback returns PAM_CONV_ERR");
		ok &= Expect(state.response_was_allocated,
		             "throwing callback allocates response before cleanup");
		ok &= Expect(cleanup.response_frees == 1 && cleanup.secret_frees == 1 &&
		                 cleanup.secret_zeroed,
		             "throwing callback wipes and frees its response");
		ConversationCleanupStateSlot() = nullptr;
		return ok;
	}

	auto ExpectDispatch() -> bool {
		bool                     ok = true;
		ConversationState        state;
		ConversationCleanupState cleanup;
		struct pam_handle        pam_handle;
		const struct pam_conv    original{.conv = TestConversation, .appdata_ptr = &state};
		PamGetItemState          get_item_state{.handle = &pam_handle, .item = &original};
		PamGetItemStateSlot()          = &get_item_state;
		ConversationCleanupStateSlot() = &cleanup;

		PamConversation conversation;
		ok &= Expect(PamConversation::Acquire(howdy::pam::testing::TestThread(), &pam_handle,
		                                      &conversation) == PAM_SUCCESS,
		             "acquires PAM conversation");

		state.response_mode = ResponseMode::kNone;
		state.result        = PAM_SUCCESS;
		const ConversationMessage info_message{
		    .style = PAM_TEXT_INFO,
		    .text  = "exact adapter text",
		};
		ok &= Expect(conversation.Send(howdy::pam::testing::TestThread(), info_message) ==
		                 PAM_SUCCESS,
		             "accepts callback without response");
		ok &= Expect(state.calls == 1 && state.message_count == 1 &&
		                 state.message_style == PAM_TEXT_INFO &&
		                 state.message_text == "exact adapter text",
		             "forwards one exact typed message");
		ok &= Expect(state.observed_appdata_ptr == &state, "preserves original appdata pointer");

		state.response_mode          = ResponseMode::kOne;
		state.response_was_allocated = false;
		state.result                 = PAM_SUCCESS;
		cleanup                      = {};
		const ConversationMessage secret_message{
		    .style = PAM_PROMPT_ECHO_OFF,
		    .text  = "secret prompt",
		};
		ok &= Expect(conversation.Send(howdy::pam::testing::TestThread(), secret_message) ==
		                 PAM_SUCCESS,
		             "accepts callback with one response");
		ok &= Expect(state.response_was_allocated, "callback returned one response");
		ok &= Expect(cleanup.response_frees == 1 && cleanup.secret_frees == 1 &&
		                 cleanup.secret_zeroed,
		             "send frees the response returned on success");
		ok &= Expect(state.message_style == PAM_PROMPT_ECHO_OFF &&
		                 state.message_text == "secret prompt",
		             "forwards prompt style and text");

		state.response_was_allocated = false;
		state.result                 = PAM_CONV_ERR;
		cleanup                      = {};
		const ConversationMessage error_message{.style = PAM_ERROR_MSG, .text = "failed callback"};
		ok &= Expect(conversation.Send(howdy::pam::testing::TestThread(), error_message) ==
		                 PAM_CONV_ERR,
		             "propagates callback failure status");
		ok &= Expect(state.response_was_allocated, "callback returned a response on failure");
		ok &= Expect(cleanup.response_frees == 1 && cleanup.secret_frees == 1 &&
		                 cleanup.secret_zeroed,
		             "send frees response returned on callback failure");
		ConversationCleanupStateSlot() = nullptr;
		return ok;
	}

}  // namespace

auto main() -> int {
	const bool acquire_ok  = ExpectAcquireValidation();
	const bool dispatch_ok = ExpectDispatch();
	const bool throw_ok    = ExpectThrowingCallbackCleanup();
	return acquire_ok && dispatch_ok && throw_ok && ExpectWrongThreadRefusal() ? 0 : 1;
}
