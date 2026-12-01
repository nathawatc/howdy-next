#pragma once

#include "base/capture_device_path_syntax.hpp"
#include "support/capture_device_path.hpp"

#include <filesystem>
#include <optional>
#include <string_view>

namespace howdy::native::support_testing {

	class CaptureDeviceSyntaxTestAccess {
	public:
		[[nodiscard]] static auto Parse(std::string_view device, const std::filesystem::path &root)
		    -> std::optional<CaptureDevicePathSyntax> {
			return CaptureDevicePathSyntax::ParseUnder(device, root);
		}
	};

	[[nodiscard]] inline auto IsAllowedCaptureDevicePath(std::string_view             device,
	                                                     const std::filesystem::path &root)
	    -> bool {
		const auto syntax = CaptureDeviceSyntaxTestAccess::Parse(device, root);
		return syntax && VerifyCaptureDevice(*syntax).has_value();
	}

}  // namespace howdy::native::support_testing
