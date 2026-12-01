#include "prompt/pam_conversation.hpp"

#include "module/caller_thread.hpp"
#include "prompt/conversation_response.hpp"

#include <sys/syslog.h>

namespace {

	class ConversationResponseOwner final {
	public:
		ConversationResponseOwner() = default;

		~ConversationResponseOwner() {
			howdy::pam::SecureFreeConversationResponses(&responses_, 1);
		}

		ConversationResponseOwner(const ConversationResponseOwner &)                     = delete;
		auto operator=(const ConversationResponseOwner &) -> ConversationResponseOwner & = delete;
		ConversationResponseOwner(ConversationResponseOwner &&)                          = delete;
		auto operator=(ConversationResponseOwner &&) -> ConversationResponseOwner &      = delete;

		[[nodiscard]] auto Pointer() -> struct pam_response ** {
			return &responses_;
		}

	private:
		struct pam_response *responses_ = nullptr;
	};

}  // namespace

namespace howdy::pam {

	PamConversation::PamConversation(struct pam_conv callback)
	    : callback_(callback) {}

	auto PamConversation::Acquire(const CallerThreadToken &token, pam_handle_t *pamh,
	                              PamConversation *output) noexcept -> int {
		if (!token.Check() || pamh == nullptr || output == nullptr) {
			PamLog(token, pamh, LOG_ERR, "PAM conversation is unavailable");
			return PAM_SYSTEM_ERR;
		}

		const void *item   = nullptr;
		const int   status = pam_get_item(pamh, PAM_CONV, &item);
		if (status != PAM_SUCCESS) {
			PamLog(token, pamh, LOG_ERR, "PAM conversation is unavailable");
			return status;
		}
		if (item == nullptr) {
			PamLog(token, pamh, LOG_ERR, "PAM conversation is not available");
			return PAM_SYSTEM_ERR;
		}

		const auto *callback = static_cast<const struct pam_conv *>(item);
		if (callback->conv == nullptr) {
			PamLog(token, pamh, LOG_ERR, "PAM conversation is not available");
			return PAM_SYSTEM_ERR;
		}

		*output = PamConversation(*callback);
		return PAM_SUCCESS;
	}

	auto PamConversation::Send(const CallerThreadToken   &token,
	                           const ConversationMessage &message) const noexcept -> int {
		if (!token.Check() || callback_.conv == nullptr) {
			return PAM_SYSTEM_ERR;
		}

		const struct pam_message pam_message{
		    .msg_style = message.style,
		    .msg       = message.text.c_str(),
		};
		const struct pam_message *message_pointer = &pam_message;
		ConversationResponseOwner response_owner;

		try {
			return callback_.conv(1, &message_pointer, response_owner.Pointer(),
			                      callback_.appdata_ptr);
		} catch (...) {
			return PAM_CONV_ERR;
		}
	}

}  // namespace howdy::pam
