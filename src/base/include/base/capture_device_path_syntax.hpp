#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace howdy::native {

	inline constexpr auto kNoCaptureDevice = "none";

	inline constexpr std::array<std::string_view, 4> kAcceptedCaptureDevicePatterns = {
	    kNoCaptureDevice,
	    "/dev/video*",
	    "/dev/v4l/by-path/*",
	    "/dev/v4l/by-id/*",
	};

	enum class CaptureDevicePathKind : std::uint8_t {
		// Empty or "none": no camera configured.
		kNone,
		// /dev/video*, or one entry under /dev/v4l/by-path or /dev/v4l/by-id.
		kDevice,
	};

	namespace support_testing {
		class CaptureDeviceSyntaxTestAccess;
	}  // namespace support_testing

	// A capture device setting whose spelling is acceptable. Parsing looks at the text only, with
	// no normalization; support/capture_device_path.hpp checks what the path names on the system.
	class CaptureDevicePathSyntax {
	public:
		[[nodiscard]] static auto Parse(std::string_view device_path)
		    -> std::optional<CaptureDevicePathSyntax> {
			return ParseUnder(device_path, {});
		}

		[[nodiscard]] auto Kind() const -> CaptureDevicePathKind {
			return kind_;
		}

		// Empty for kNone.
		[[nodiscard]] auto Path() const -> const std::filesystem::path & {
			return path_;
		}

		// Whether `path` is spelled as a direct /dev/video* node under this setting's /dev.
		[[nodiscard]] auto IsDirectVideoDevice(const std::filesystem::path &path) const -> bool {
			return path.parent_path() == dev_dir_ && path.filename().string().starts_with("video");
		}

	private:
		friend class support_testing::CaptureDeviceSyntaxTestAccess;

		// As Parse, with /dev relocated below `root` for tests; an empty root is the real /dev.
		[[nodiscard]] static auto ParseUnder(std::string_view             device_path,
		                                     const std::filesystem::path &root)
		    -> std::optional<CaptureDevicePathSyntax> {
			// NUL truncates paths; INI continuations join indented settings with a newline.
			if (device_path.contains('\0') || device_path.contains('\r') ||
			    device_path.contains('\n')) {
				return std::nullopt;
			}
			const auto dev_dir =
			    root.empty() ? std::filesystem::path("/dev") : (root / "dev").lexically_normal();
			if (device_path.empty() || device_path == kNoCaptureDevice) {
				return CaptureDevicePathSyntax(CaptureDevicePathKind::kNone, {}, dev_dir);
			}
			CaptureDevicePathSyntax syntax(CaptureDevicePathKind::kDevice,
			                               std::filesystem::path{std::string(device_path)},
			                               dev_dir);
			if (!syntax.IsDirectVideoDevice(syntax.path_) && !syntax.IsV4lPersistentDevice()) {
				return std::nullopt;
			}
			return syntax;
		}

		CaptureDevicePathSyntax(CaptureDevicePathKind kind, std::filesystem::path path,
		                        std::filesystem::path dev_dir)
		    : kind_(kind)
		    , path_(std::move(path))
		    , dev_dir_(std::move(dev_dir)) {}

		[[nodiscard]] auto IsV4lPersistentDevice() const -> bool {
			const auto parent   = path_.parent_path();
			const auto filename = path_.filename().string();
			return (parent == dev_dir_ / "v4l/by-path" || parent == dev_dir_ / "v4l/by-id") &&
			       !filename.empty() && filename != "." && filename != "..";
		}

		CaptureDevicePathKind kind_;
		std::filesystem::path path_;
		std::filesystem::path dev_dir_;
	};

}  // namespace howdy::native
