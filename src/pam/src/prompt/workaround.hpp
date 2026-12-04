#pragma once

#include "pam_catalog/pam_option_catalog.hpp"

namespace howdy::pam {

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	ShouldAskForPassword(bool ask_auth_tok, Workaround workaround, bool auth_token_available)
	    -> bool;

}  // namespace howdy::pam
