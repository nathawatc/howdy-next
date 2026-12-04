#pragma once

#include <security/pam_modules.h>

namespace howdy::pam {

	[[nodiscard]] auto PamAuthenticate(pam_handle_t *pamh, int flags, int argc,
	                                   const char **argv) noexcept -> int;

}  // namespace howdy::pam
