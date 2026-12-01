#pragma once

#include "base/capture_device_path_syntax.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string_view>
#include <utility>

namespace howdy::native {

	enum class CaptureDeviceError : std::uint8_t {
		kInvalidSyntax,
		// lstat failed for a reason other than a missing entry.
		kLookupFailed,
		kResolveFailed,
		// The path resolves to something other than /dev/video*.
		kNotVideoDevice,
		kNotCharacterDevice,
	};

	class VerifiedCaptureDevice;
	[[nodiscard]] auto VerifyCaptureDevice(const CaptureDevicePathSyntax &syntax)
	    -> std::expected<VerifiedCaptureDevice, CaptureDeviceError>;

	// Present devices carry the resolved /dev/video* path. OpenCV still opens that path by name
	// and can see a replacement after validation (INV-CAP-TOCTOU).
	class VerifiedCaptureDevice final {
	public:
		VerifiedCaptureDevice(VerifiedCaptureDevice &&) noexcept                     = default;
		auto operator=(VerifiedCaptureDevice &&) noexcept -> VerifiedCaptureDevice & = default;
		VerifiedCaptureDevice(const VerifiedCaptureDevice &)                         = delete;
		auto operator=(const VerifiedCaptureDevice &) -> VerifiedCaptureDevice &     = delete;
		~VerifiedCaptureDevice()                                                     = default;

		[[nodiscard]] auto Kind() const noexcept -> CaptureDevicePathKind {
			return kind_;
		}

		[[nodiscard]] auto Path() const noexcept -> const std::filesystem::path & {
			return path_;
		}

		[[nodiscard]] auto Present() const noexcept -> bool {
			return present_;
		}

	private:
		friend auto VerifyCaptureDevice(const CaptureDevicePathSyntax &syntax)
		    -> std::expected<VerifiedCaptureDevice, CaptureDeviceError>;

		struct Device {
			CaptureDevicePathKind kind = CaptureDevicePathKind::kNone;
			std::filesystem::path path;
			bool                  present = false;
		};

		explicit VerifiedCaptureDevice(Device device)
		    : kind_(device.kind)
		    , path_(std::move(device.path))
		    , present_(device.present) {}

		CaptureDevicePathKind kind_;
		std::filesystem::path path_;
		bool                  present_;
	};

	[[nodiscard]] auto ResolveCaptureDevice(std::string_view configured_path)
	    -> std::expected<VerifiedCaptureDevice, CaptureDeviceError>;

	[[nodiscard]] auto IsAllowedCaptureDevicePath(std::string_view device_path) -> bool;

}  // namespace howdy::native
