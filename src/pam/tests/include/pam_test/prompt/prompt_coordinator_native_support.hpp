#pragma once
#include "pam_test/pam_test_support.hpp"
#include "pam_test/prompt/prompt_coordinator_fake.hpp"

#include <security/pam_appl.h>

namespace howdy::test::prompt_coordinator {

	inline auto OriginalConversation(int num_msg, const struct pam_message **messages,
	                                 struct pam_response **response, void *appdata_ptr) -> int {
		(void)num_msg;
		(void)messages;
		if (response != nullptr) {
			*response = nullptr;
		}
		if (appdata_ptr != nullptr) {
			++static_cast<FakeContext *>(appdata_ptr)->original_conversation_calls;
		}
		return PAM_CONV_ERR;
	}

	class NativePamFixture {
	public:
		NativePamFixture(NativePamFixture &&)                     = delete;
		auto operator=(NativePamFixture &&) -> NativePamFixture & = delete;

		explicit NativePamFixture(FakeContext *context)
		    : original_conv_{.conv = OriginalConversation, .appdata_ptr = context} {}

		NativePamFixture(const NativePamFixture &)                     = delete;
		auto operator=(const NativePamFixture &) -> NativePamFixture & = delete;

		~NativePamFixture() {
			PamEndForTest(pamh_, PAM_SUCCESS);
		}

		auto Start() -> bool {
			return howdy::test::PamStartForTest("howdy-prompt-coordinator-test", "test-user",
			                                    &original_conv_, &pamh_) == PAM_SUCCESS;
		}

		[[nodiscard]] auto Pamh() const -> pam_handle_t * {
			return pamh_;
		}

	private:
		struct pam_conv original_conv_{};
		pam_handle_t   *pamh_ = nullptr;
	};

}  // namespace howdy::test::prompt_coordinator
