#pragma once

#include "base/capture_device_path_syntax.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string_view>
#include <system_error>

#include <sys/stat.h>

namespace howdy::native {

	enum class CaptureDeviceError : std::uint8_t {
		// lstat failed for a reason other than a missing entry.
		kLookupFailed,
		kResolveFailed,
		// The path resolves to something other than /dev/video*.
		kNotVideoDevice,
		kNotCharacterDevice,
	};

	// A capture device setting checked against the filesystem. A configured path with no entry yet
	// is accepted (`present` false), so a camera plugged in later still opens.
	struct VerifiedCaptureDevice {
		CaptureDevicePathKind kind = CaptureDevicePathKind::kNone;
		std::filesystem::path path;
		bool                  present = false;
	};

	// Follows the setting's links: the final target must be a /dev/video* character device.
	inline auto VerifyCaptureDevice(const CaptureDevicePathSyntax &syntax)
	    -> std::expected<VerifiedCaptureDevice, CaptureDeviceError> {
		if (syntax.Kind() == CaptureDevicePathKind::kNone) {
			return VerifiedCaptureDevice{};
		}
		const auto     &path = syntax.Path();
		std::error_code ec;
		const auto      entry_status = std::filesystem::symlink_status(path, ec);
		if (ec && ec != std::errc::no_such_file_or_directory) {
			return std::unexpected(CaptureDeviceError::kLookupFailed);
		}
		if (ec || entry_status.type() == std::filesystem::file_type::not_found) {
			return VerifiedCaptureDevice{.kind = syntax.Kind(), .path = path, .present = false};
		}

		const auto resolved_path = std::filesystem::canonical(path, ec);
		if (ec) {
			return std::unexpected(CaptureDeviceError::kResolveFailed);
		}
		if (!syntax.IsDirectVideoDevice(resolved_path)) {
			return std::unexpected(CaptureDeviceError::kNotVideoDevice);
		}
		struct stat file_stat{};
		if (stat(resolved_path.c_str(), &file_stat) != 0 || !S_ISCHR(file_stat.st_mode)) {
			return std::unexpected(CaptureDeviceError::kNotCharacterDevice);
		}
		return VerifiedCaptureDevice{.kind = syntax.Kind(), .path = path, .present = true};
	}

	namespace detail {

		// As IsAllowedCaptureDevicePath, with /dev relocated below `root` for tests.
		inline auto IsAllowedCaptureDevicePath(std::string_view             device_path,
		                                       const std::filesystem::path &root) -> bool {
			const auto syntax = CaptureDevicePathSyntax::ParseUnder(device_path, root);
			return syntax.has_value() && VerifyCaptureDevice(*syntax).has_value();
		}

	}  // namespace detail

	inline auto IsAllowedCaptureDevicePath(std::string_view device_path) -> bool {
		return detail::IsAllowedCaptureDevicePath(device_path, {});
	}

}  // namespace howdy::native
