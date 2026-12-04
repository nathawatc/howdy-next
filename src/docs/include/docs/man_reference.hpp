#pragma once

#include "command_catalog/command_catalog.hpp"
#include "config_schema/config_schema.hpp"
#include "pam_catalog/pam_option_catalog.hpp"

#include <span>
#include <string>
#include <string_view>

namespace howdy::docs {

	struct RenderResult {
		std::string output;
		std::string error;
	};

	[[nodiscard]] inline auto RenderSucceeded(const RenderResult &result) noexcept -> bool {
		return result.error.empty();
	}

	[[nodiscard]] auto EscapeRoff(std::string_view value) -> std::string;

	[[nodiscard]] auto RenderCommandReference(std::span<const native::CommandDescriptor> commands)
	    -> RenderResult;
	[[nodiscard]] auto
	RenderGlobalOptionReference(std::span<const native::GlobalOptionDescriptor> options)
	    -> RenderResult;
	[[nodiscard]] auto
	RenderWorkaroundReference(std::span<const pam::WorkaroundDescriptor> workarounds,
	                          pam::Workaround default_mode) -> RenderResult;
	[[nodiscard]] auto
	RenderConfigOptionReference(std::span<const native::config_schema::Option> options)
	    -> RenderResult;

}  // namespace howdy::docs
