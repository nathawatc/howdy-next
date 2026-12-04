#pragma once

#include "pam_catalog/pam_option_catalog.hpp"

namespace howdy::pam {

	struct PamModuleArguments {
		int                flags = 0;
		int                argc  = 0;
		const char *const *argv  = nullptr;
	};

	struct PamOptions {
		Workaround workaround = Workaround::kOff;
	};

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	ParsePamOptions(PamModuleArguments arguments) -> PamOptions;

}  // namespace howdy::pam
