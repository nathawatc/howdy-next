#include "base/capture_device_path_syntax.hpp"
#include "test_support.hpp"

#include <array>
#include <string>
#include <string_view>

namespace {

	using howdy::native::CaptureDevicePathKind;
	using howdy::native::CaptureDevicePathSyntax;
	using howdy::test::Expect;

	struct SyntaxCase {
		std::string_view path;
		bool             accepted = false;
		std::string_view reason;
	};

}  // namespace

auto main() -> int {
	using namespace std::string_view_literals;
	bool ok = true;

	// Spelling only: nothing here touches the filesystem, and nothing is normalized.
	const auto cases = std::to_array<SyntaxCase>({
	    {.path = "", .accepted = true, .reason = "empty means no camera"},
	    {.path = "none", .accepted = true, .reason = "the none sentinel"},
	    {.path = "/dev/video0", .accepted = true, .reason = "a direct video node"},
	    {.path = "/dev/video", .accepted = true, .reason = "a /dev/video alias"},
	    {.path = "/dev/v4l/by-id/usb-camera", .accepted = true, .reason = "a by-id link"},
	    {.path = "/dev/v4l/by-path/pci-camera", .accepted = true, .reason = "a by-path link"},
	    {.path = "/dev/video0\ntimeout = 12", .reason = "a continued video node"},
	    {.path = "/dev/v4l/by-id/usb\rcamera", .reason = "a carriage return in a by-id entry"},
	    {.path = "/dev/v4l/by-path/pci-camera\r\n", .reason = "a CRLF suffix on a by-path entry"},
	    {.path = "/dev/video0/", .reason = "a trailing separator"},
	    {.path = "/dev/../dev/video0", .reason = "an unnormalized parent"},
	    {.path = "/dev/v4l/by-id/", .reason = "an empty by-id entry"},
	    {.path = "/dev/v4l/by-id/.", .reason = "a dot by-id entry"},
	    {.path = "/dev/v4l/by-path/..", .reason = "a dot-dot by-path entry"},
	    {.path = "..", .reason = "a bare dot-dot"},
	    {.path = "dev/video0", .reason = "a relative path"},
	    {.path = "/dev/v4l/by-id/a/b", .reason = "a nested by-id entry"},
	    {.path = "/dev/null", .reason = "a non-video node"},
	    {.path = "/tmp/video0", .reason = "a video name outside /dev"},
	    {.path = "/dev/video0\0/../null"sv, .reason = "an embedded NUL"},
	    {.path = "none\0x"sv, .reason = "an embedded NUL after none"},
	});
	for (const auto &test_case : cases) {
		const auto syntax = CaptureDevicePathSyntax::Parse(test_case.path);
		ok &= Expect(syntax.has_value() == test_case.accepted,
		             std::string(test_case.accepted ? "accepts " : "rejects ") +
		                 std::string(test_case.reason));
	}

	const auto none = CaptureDevicePathSyntax::Parse("none");
	ok &= Expect(none.has_value() && none->Kind() == CaptureDevicePathKind::kNone &&
	                 none->Path().empty(),
	             "none parses as no device with no path");
	const auto device = CaptureDevicePathSyntax::Parse("/dev/video2");
	ok &= Expect(device.has_value() && device->Kind() == CaptureDevicePathKind::kDevice &&
	                 device->Path() == "/dev/video2",
	             "a device keeps its exact spelling");
	ok &= Expect(!CaptureDevicePathSyntax::Parse("/fake/dev/video0"),
	             "paths outside the system /dev are refused");
	return ok ? 0 : 1;
}
