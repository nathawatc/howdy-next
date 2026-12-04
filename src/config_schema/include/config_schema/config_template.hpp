#pragma once

#include "config_schema/config_schema.hpp"

#include <span>
#include <string>

namespace howdy::native::config_template {

	struct ConfigTemplateRenderResult {
		bool        ok = false;
		std::string content;
		std::string error;
	};

	[[nodiscard]] auto RenderDefaultConfig(std::span<const config_schema::Option> options)
	    -> ConfigTemplateRenderResult;

}  // namespace howdy::native::config_template
