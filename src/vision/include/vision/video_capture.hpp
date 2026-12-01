#pragma once

#include "config_schema/runtime_config.hpp"
#include "support/capture_device_path.hpp"

#include <expected>
#include <memory>
#include <string>
#include <string_view>

#include <opencv2/videoio.hpp>

namespace howdy::native {
	inline constexpr auto kCameraReadFailureMessage = "Could not capture a camera frame";

	struct CaptureSettings {
		std::string device_path;
		bool        warn_no_device = true;
		bool        force_mjpeg    = false;
		int         frame_width    = -1;
		int         frame_height   = -1;
		int         device_fps     = 0;
	};

	[[nodiscard]] auto LoadCaptureSettings(const VideoConfig &config) -> CaptureSettings;

	class VideoCaptureTestAccess;

	class VideoCapture {
	public:
		explicit VideoCapture(CaptureSettings settings);

		[[nodiscard]] auto ConfiguredDevice() const -> std::string_view;
		[[nodiscard]] auto Open(const VerifiedCaptureDevice &device, bool perform_warm_up = true)
		    -> bool;
		[[nodiscard]] auto
		Open(const std::expected<VerifiedCaptureDevice, CaptureDeviceError> &device,
		     bool perform_warm_up = true) -> bool;
		[[nodiscard]] auto WarmUp() -> bool;
		[[nodiscard]] auto Read(cv::Mat &frame, cv::Mat *gray_frame = nullptr) -> bool;
		void               Release();

		[[nodiscard]] auto Set(int property, double value) -> bool;

		[[nodiscard]] auto ErrorMessage() const -> const std::string &;

	private:
		class FrameReader {
		public:
			FrameReader()                                        = default;
			FrameReader(const FrameReader &)                     = delete;
			auto operator=(const FrameReader &) -> FrameReader & = delete;
			FrameReader(FrameReader &&)                          = delete;
			auto operator=(FrameReader &&) -> FrameReader &      = delete;
			virtual ~FrameReader()                               = default;
			virtual auto Read(cv::Mat &frame) -> bool            = 0;
		};

		VideoCapture(CaptureSettings settings, std::shared_ptr<FrameReader> frame_reader);

		auto Grab() -> bool;

		friend class VideoCaptureTestAccess;

		CaptureSettings              settings_;
		cv::VideoCapture             capture_;
		std::shared_ptr<FrameReader> frame_reader_;
		std::string                  error_message_;
	};

}  // namespace howdy::native
