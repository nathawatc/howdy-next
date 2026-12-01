#include "prompt/observed_prompt_conversation.hpp"

#include "conversation_restore/internal.hpp"
#include "module/caller_thread.hpp"
#include "prompt/conversation_response.hpp"
#include "prompt/conversation_restore.hpp"

#include <atomic>
#include <cstddef>
#include <exception>
#include <memory>
#include <span>
#include <thread>

#include <sys/syslog.h>

namespace {
	using howdy::pam::CallerThreadToken;

	auto ProductionGetItem(void * /*context*/, const CallerThreadToken &token, pam_handle_t *pamh,
	                       int item_type, const void **item) -> int {
		return token.Check() ? pam_get_item(pamh, item_type, item) : PAM_SYSTEM_ERR;
	}

	auto ProductionSetItem(void * /*context*/, const CallerThreadToken &token, pam_handle_t *pamh,
	                       int item_type, const void *item) -> int {
		return token.Check() ? pam_set_item(pamh, item_type, item) : PAM_SYSTEM_ERR;
	}

}  // namespace

namespace howdy::pam {

	struct ObservedPromptConversation::DispatchContext {
		const std::thread::id caller = std::this_thread::get_id();
		struct pam_conv       original{};
		SecretPromptObserver  observer{};
		std::atomic<bool>     fail_closed{false};
	};

	ObservedPromptConversation::ObservedPromptConversation(const CallerThreadToken &token,
	                                                       pam_handle_t            *pamh,
	                                                       SecretPromptObserver     observer)
	    : ObservedPromptConversation(token, pamh, observer, ProductionOperations()) {}

	ObservedPromptConversation::ObservedPromptConversation(const CallerThreadToken &token,
	                                                       pam_handle_t            *pamh,
	                                                       SecretPromptObserver     observer,
	                                                       Operations               operations)
	    : pamh_(pamh)
	    , operations_(operations) {
		const void *conversation_item = nullptr;
		if (!token.Check() || pamh_ == nullptr || observer.begin == nullptr ||
		    observer.end == nullptr || operations_.get_item == nullptr ||
		    operations_.get_item(operations_.context, token, pamh_, PAM_CONV, &conversation_item) !=
		        PAM_SUCCESS ||
		    conversation_item == nullptr) {
			return;
		}

		const auto original = *static_cast<const struct pam_conv *>(conversation_item);
		if (original.conv == nullptr) {
			return;
		}
		context_           = std::make_unique<DispatchContext>();
		context_->original = original;
		context_->observer = observer;
		override_conv_     = {.conv = Dispatch, .appdata_ptr = context_.get()};
	}

	auto ObservedPromptConversation::ProductionOperations() -> Operations {
		return {
		    .get_item = ProductionGetItem,
		    .set_item = ProductionSetItem,
		};
	}

	ObservedPromptConversation::~ObservedPromptConversation() {
		if (installed_ && context_ != nullptr) {
			RetainUnsafeContext();
		}
	}

	auto ObservedPromptConversation::Available() const -> bool {
		return pamh_ != nullptr && context_ != nullptr;
	}

	auto ObservedPromptConversation::Install(const CallerThreadToken &token) -> int {
		if (!token.Check() || !Available() || context_->caller != std::this_thread::get_id() ||
		    operations_.set_item == nullptr) {
			return PAM_SYSTEM_ERR;
		}
		const int result =
		    operations_.set_item(operations_.context, token, pamh_, PAM_CONV, &override_conv_);
		if (result == PAM_SUCCESS) {
			installed_ = true;
		}
		return result;
	}

	auto ObservedPromptConversation::Dispatch(int num_msg, const struct pam_message **messages,
	                                          struct pam_response **response, void *appdata_ptr)
	    -> int {
		if (response == nullptr) {
			return PAM_CONV_ERR;
		}
		*response = nullptr;
		try {
			auto const *context = static_cast<DispatchContext *>(appdata_ptr);
			if (context == nullptr || num_msg <= 0 || messages == nullptr ||
			    context->fail_closed.load() || context->caller != std::this_thread::get_id()) {
				return PAM_CONV_ERR;
			}

			bool secret_prompt_observed = false;
			for (const auto *message : std::span(messages, static_cast<std::size_t>(num_msg))) {
				if (message == nullptr) {
					return PAM_CONV_ERR;
				}
				secret_prompt_observed |= message->msg_style == PAM_PROMPT_ECHO_OFF;
			}
			SecretPromptGeneration generation = 0;
			if (secret_prompt_observed) {
				generation = context->observer.begin(context->observer.context);
			}

			class PromptGenerationScope {
			public:
				PromptGenerationScope(SecretPromptObserver   observer,
				                      SecretPromptGeneration generation)
				    : observer_(observer)
				    , generation_(generation) {}

				PromptGenerationScope(const PromptGenerationScope &)                     = delete;
				auto operator=(const PromptGenerationScope &) -> PromptGenerationScope & = delete;
				PromptGenerationScope(PromptGenerationScope &&)                          = delete;
				auto operator=(PromptGenerationScope &&) -> PromptGenerationScope &      = delete;

				~PromptGenerationScope() noexcept {
					if (generation_ != 0) {
						try {
							observer_.end(observer_.context, generation_);
						} catch (...) {
							syslog(LOG_AUTHPRIV | LOG_ERR,
							       "Secret prompt generation cleanup failed");
						}
					}
				}

			private:
				SecretPromptObserver   observer_{};
				SecretPromptGeneration generation_ = 0;
			};

			const PromptGenerationScope generation_scope{context->observer, generation};

			const int result =
			    context->original.conv(num_msg, messages, response, context->original.appdata_ptr);
			if (result != PAM_SUCCESS) {
				SecureFreeConversationResponses(response, num_msg);
			}
			return result;
		} catch (const std::exception &error) {
			syslog(LOG_AUTHPRIV | LOG_ERR,
			       "Unhandled C++ exception in observed PAM conversation: %s", error.what());
		} catch (...) {
			syslog(LOG_AUTHPRIV | LOG_ERR,
			       "Unhandled non-standard exception in observed PAM conversation");
		}
		SecureFreeConversationResponses(response, num_msg);
		return PAM_CONV_ERR;
	}

	void ObservedPromptConversation::RetainUnsafeContext() noexcept {
		if (context_ == nullptr) {
			return;
		}
		context_->fail_closed.store(true);
		if (!QuarantineUnsafeCallbackContext(context_)) {
			syslog(LOG_AUTHPRIV | LOG_CRIT,
			       "Observed fail-closed callback context retained outside quarantine");
		}
	}

	auto ObservedPromptConversation::RestoreOriginal(const CallerThreadToken &token) noexcept
	    -> ConversationRestoreResult {
		if (context_ != nullptr && context_->caller != std::this_thread::get_id()) {
			return ConversationRestoreResult::kUnsafe;
		}
		return RestorePamConversation(
		    token, pamh_, installed_, context_ != nullptr ? &context_->original : nullptr,
		    [this, &token](pam_handle_t *handle, int item_type, const void *item) noexcept -> int {
			    return operations_.set_item == nullptr
			               ? PAM_SYSTEM_ERR
						   : operations_.set_item(operations_.context, token, handle, item_type,
						                          item);
		    },
		    [this] noexcept -> void {
			    RetainUnsafeContext();
		    });
	}

}  // namespace howdy::pam
