#include "support/capture_device_path.hpp"

#include "base/capture_device_path_syntax.hpp"
#include "syscalls/internal.hpp"

#include <cerrno>
#include <expected>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>

#include <sys/stat.h>

namespace howdy::native {

	auto VerifyCaptureDevice(const CaptureDevicePathSyntax &syntax)
	    -> std::expected<VerifiedCaptureDevice, CaptureDeviceError> {
		if (syntax.Kind() == CaptureDevicePathKind::kNone) {
			return VerifiedCaptureDevice({});
		}
		const auto &path = syntax.Path();
		struct stat info{};
		if (syscalls::Fstatat({.directory_fd = AT_FDCWD, .path = path.c_str()}, &info,
		                      AT_SYMLINK_NOFOLLOW) != 0) {
			if (errno != ENOENT) {
				return std::unexpected(CaptureDeviceError::kLookupFailed);
			}
			// A configured entry can be absent until its device is plugged in.
			return VerifiedCaptureDevice({.kind = syntax.Kind(), .path = path});
		}

		std::error_code ec;
		auto            resolved_path = std::filesystem::canonical(path, ec);
		if (ec) {
			return std::unexpected(CaptureDeviceError::kResolveFailed);
		}
		if (!syntax.IsDirectVideoDevice(resolved_path)) {
			return std::unexpected(CaptureDeviceError::kNotVideoDevice);
		}
		struct stat file_stat{};
		if (syscalls::Fstatat({.directory_fd = AT_FDCWD, .path = resolved_path.c_str()}, &file_stat,
		                      AT_SYMLINK_NOFOLLOW) != 0 ||
		    !S_ISCHR(file_stat.st_mode)) {
			return std::unexpected(CaptureDeviceError::kNotCharacterDevice);
		}
		return VerifiedCaptureDevice(
		    {.kind = syntax.Kind(), .path = std::move(resolved_path), .present = true});
	}

	auto ResolveCaptureDevice(std::string_view configured_path)
	    -> std::expected<VerifiedCaptureDevice, CaptureDeviceError> {
		const auto syntax = CaptureDevicePathSyntax::Parse(configured_path);
		if (!syntax) {
			return std::unexpected(CaptureDeviceError::kInvalidSyntax);
		}
		return VerifyCaptureDevice(*syntax);
	}

	auto IsAllowedCaptureDevicePath(std::string_view device_path) -> bool {
		return ResolveCaptureDevice(device_path).has_value();
	}

}  // namespace howdy::native
