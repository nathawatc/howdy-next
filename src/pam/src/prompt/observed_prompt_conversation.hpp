#pragma once

#include "module/caller_thread.hpp"
#include "prompt/conversation_restore.hpp"

#include <cstdint>
#include <memory>

#include <security/pam_appl.h>

namespace howdy::pam {
	class ObservedPromptConversationTestAccess;

	using SecretPromptGeneration = std::uint64_t;
	using SecretPromptBeginFn    = SecretPromptGeneration (*)(void *context);
	using SecretPromptEndFn      = void (*)(void *context, SecretPromptGeneration generation);

	struct SecretPromptObserver {
		void               *context = nullptr;
		SecretPromptBeginFn begin   = nullptr;
		SecretPromptEndFn   end     = nullptr;
	};

	class SecretPromptConversation {
	public:
		SecretPromptConversation()                                                     = default;
		SecretPromptConversation(const SecretPromptConversation &)                     = delete;
		auto operator=(const SecretPromptConversation &) -> SecretPromptConversation & = delete;
		SecretPromptConversation(SecretPromptConversation &&)                          = delete;
		auto operator=(SecretPromptConversation &&) -> SecretPromptConversation &      = delete;
		virtual ~SecretPromptConversation()                                            = default;

		[[nodiscard]] virtual auto Available() const -> bool                      = 0;
		[[nodiscard]] virtual auto Install(const CallerThreadToken &token) -> int = 0;
		[[nodiscard]] virtual auto RestoreOriginal(const CallerThreadToken &token) noexcept
		    -> ConversationRestoreResult = 0;
	};

	class ObservedPromptConversation final : public SecretPromptConversation {
	public:
		ObservedPromptConversation(const CallerThreadToken &token, pam_handle_t *pamh,
		                           SecretPromptObserver observer);
		~ObservedPromptConversation() override;

		ObservedPromptConversation(const ObservedPromptConversation &)                     = delete;
		auto operator=(const ObservedPromptConversation &) -> ObservedPromptConversation & = delete;
		ObservedPromptConversation(ObservedPromptConversation &&)                          = delete;
		auto operator=(ObservedPromptConversation &&) -> ObservedPromptConversation &      = delete;

		[[nodiscard]] auto Available() const -> bool override;
		[[nodiscard]] auto Install(const CallerThreadToken &token) -> int override;
		[[nodiscard]] auto RestoreOriginal(const CallerThreadToken &token) noexcept
		    -> ConversationRestoreResult override;

	private:
		friend class ObservedPromptConversationTestAccess;

		struct Operations {
			void *context                                     = nullptr;
			int (*get_item)(void *context, const CallerThreadToken &token, pam_handle_t *pamh,
			                int item_type, const void **item) = nullptr;
			int (*set_item)(void *context, const CallerThreadToken &token, pam_handle_t *pamh,
			                int item_type, const void *item)  = nullptr;
		};
		struct DispatchContext;

		ObservedPromptConversation(const CallerThreadToken &token, pam_handle_t *pamh,
		                           SecretPromptObserver observer, Operations operations);
		static auto ProductionOperations() -> Operations;

		static auto Dispatch(int num_msg, const struct pam_message **messages,
		                     struct pam_response **response, void *appdata_ptr) -> int;
		void        RetainUnsafeContext() noexcept;

		pam_handle_t                    *pamh_ = nullptr;
		Operations                       operations_{};
		std::unique_ptr<DispatchContext> context_;
		struct pam_conv                  override_conv_{};
		bool                             installed_ = false;
	};

}  // namespace howdy::pam
