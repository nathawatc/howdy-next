#include "vision/video_capture.hpp"

#include "base/capture_device_path_syntax.hpp"
#include "base/frame_limits.hpp"
#include "config_schema/runtime_config.hpp"
#include "support/capture_device_path.hpp"
#include "vision/frame_validation.hpp"

#include <cstddef>
#include <expected>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <opencv2/core/exception.hpp>
#include <opencv2/core/mat.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

namespace howdy::native {

	namespace {

		constexpr auto kCameraNotOpenMessage        = "Camera is not open";
		constexpr auto kOpenCvOpenCameraErrorPrefix = "OpenCV failed while opening camera device ";

		auto AcceptedCaptureDevicePatternsText() -> std::string {
			std::string text;
			bool        first = true;
			for (std::size_t index = 0; index < kAcceptedCaptureDevicePatterns.size(); ++index) {
				const auto pattern = kAcceptedCaptureDevicePatterns.at(index);
				if (pattern == kNoCaptureDevice) {
					continue;
				}
				if (!first) {
					text += (index + 1 == kAcceptedCaptureDevicePatterns.size()) ? ", or " : ", ";
				}
				text += pattern;
				first = false;
			}
			return text;
		}

	}  // namespace

	auto LoadCaptureSettings(const VideoConfig &config) -> CaptureSettings {
		return CaptureSettings{
		    .device_path    = config.device_path,
		    .warn_no_device = config.warn_no_device,
		    .force_mjpeg    = config.force_mjpeg,
		    .frame_width    = config.frame_width,
		    .frame_height   = config.frame_height,
		    .device_fps     = config.device_fps,
		};
	}

	VideoCapture::VideoCapture(CaptureSettings settings)
	    : settings_(std::move(settings)) {}

	VideoCapture::VideoCapture(CaptureSettings settings, std::shared_ptr<FrameReader> frame_reader)
	    : settings_(std::move(settings))
	    , frame_reader_(std::move(frame_reader)) {}

	auto VideoCapture::ConfiguredDevice() const -> std::string_view {
		return settings_.device_path;
	}

	auto VideoCapture::Open(const std::expected<VerifiedCaptureDevice, CaptureDeviceError> &device,
	                        bool perform_warm_up) -> bool {
		if (device) {
			return Open(*device, perform_warm_up);
		}
		Release();
		if (device.error() == CaptureDeviceError::kLookupFailed) {
			error_message_ = "Failed to inspect configured camera device: " + settings_.device_path;
		} else {
			error_message_ = "Configured camera device must be a " +
			                 AcceptedCaptureDevicePatternsText() +
			                 " character device: " + settings_.device_path;
		}
		return false;
	}

	auto VideoCapture::Open(const VerifiedCaptureDevice &device, bool perform_warm_up) -> bool {
		Release();
		error_message_.clear();
		if (device.Kind() == CaptureDevicePathKind::kNone) {
			error_message_ = "Camera is not configured; set video.device_path";
			return false;
		}
		if (!device.Present()) {
			error_message_ =
			    settings_.warn_no_device
			        ? "Configured camera device does not exist: " + settings_.device_path
			        : "Failed to open camera device: " + settings_.device_path;
			return false;
		}

		try {
			capture_.open(device.Path().native(), cv::CAP_V4L);
			if (!capture_.isOpened()) {
				error_message_ = "Failed to open camera device: " + settings_.device_path;
				return false;
			}

			if (settings_.device_fps > 0) {
				capture_.set(cv::CAP_PROP_FPS, settings_.device_fps);
			}
			if (settings_.force_mjpeg) {
				capture_.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
			}
			if (settings_.frame_width != -1) {
				capture_.set(cv::CAP_PROP_FRAME_WIDTH, settings_.frame_width);
			}
			if (settings_.frame_height != -1) {
				capture_.set(cv::CAP_PROP_FRAME_HEIGHT, settings_.frame_height);
			}

			if (perform_warm_up && !WarmUp()) {
				return false;
			}
			return true;
		} catch (const cv::Exception &error) {
			Release();
			error_message_ = std::string(kOpenCvOpenCameraErrorPrefix) + settings_.device_path +
			                 ": " + error.what();
			return false;
		}
	}

	auto VideoCapture::WarmUp() -> bool {
		try {
			// Keep a warm-up grab for compatibility with existing behavior; some
			// devices may fail the first grab immediately after open and recover on
			// subsequent reads.
			(void)Grab();
			error_message_.clear();
			return true;
		} catch (const cv::Exception &error) {
			Release();
			error_message_ = std::string(kOpenCvOpenCameraErrorPrefix) + settings_.device_path +
			                 ": " + error.what();
			return false;
		}
	}

	auto VideoCapture::Grab() -> bool {
		if (!capture_.isOpened()) {
			error_message_ = kCameraNotOpenMessage;
			return false;
		}

		if (!capture_.grab()) {
			error_message_ = "Failed to grab a frame from camera";
			return false;
		}
		error_message_.clear();
		return true;
	}

	auto VideoCapture::Read(cv::Mat &frame, cv::Mat *gray_frame) -> bool {
		if (!frame_reader_ && !capture_.isOpened()) {
			error_message_ = kCameraNotOpenMessage;
			return false;
		}

		try {
			const bool read_ok = frame_reader_ ? frame_reader_->Read(frame) : capture_.read(frame);
			if (!read_ok) {
				error_message_ = kCameraReadFailureMessage;
				return false;
			}

			switch (ValidateFrame(frame, FrameChannelPolicy::kCameraInput)) {
				case FrameValidationStatus::kValid:
					break;
				case FrameValidationStatus::kEmpty:
					error_message_ = "Camera returned an empty frame";
					return false;
				case FrameValidationStatus::kUnsupportedDimensions:
					error_message_ =
					    std::format("Camera returned unsupported frame dimensions: {}", frame.dims);
					return false;
				case FrameValidationStatus::kOversizedDimensions:
					error_message_ =
					    std::format("Camera returned oversized frame dimensions: {}x{} (max "
						            "supported dimension: {})",
						            frame.cols, frame.rows, kMaxFrameDimension);
					return false;
				case FrameValidationStatus::kUnsupportedChannelCount:
					error_message_ = std::format(
					    "Camera returned unsupported frame channel count: {}", frame.channels());
					return false;
				case FrameValidationStatus::kUnsupportedPixelType:
					error_message_ = std::format("Camera returned unsupported frame pixel type: {}",
					                             frame.type());
					return false;
			}

			if (gray_frame != nullptr) {
				if (frame.channels() == 3) {
					cv::cvtColor(frame, *gray_frame, cv::COLOR_BGR2GRAY);
				} else if (frame.channels() == 4) {
					cv::cvtColor(frame, *gray_frame, cv::COLOR_BGRA2GRAY);
				} else if (frame.channels() == 1) {
					*gray_frame = frame;
				}
			}

			error_message_.clear();
			return true;
		} catch (const cv::Exception &error) {
			error_message_ =
			    "OpenCV failed while reading camera frame: " + std::string(error.what());
			return false;
		}
	}

	void VideoCapture::Release() {
		if (capture_.isOpened()) {
			capture_.release();
		}
	}

	auto VideoCapture::Set(int property, double value) -> bool {
		return capture_.isOpened() && capture_.set(property, value);
	}

	auto VideoCapture::ErrorMessage() const -> const std::string & {
		return error_message_;
	}

}  // namespace howdy::native
