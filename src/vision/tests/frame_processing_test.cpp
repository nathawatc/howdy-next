#include "base/frame_limits.hpp"
#include "config_schema/runtime_config.hpp"
#include "test_support.hpp"
#include "vision/frame_processing.hpp"
#include "vision/frame_validation.hpp"

#include <array>
#include <cstddef>
#include <limits>
#include <optional>

#include <opencv2/core.hpp>
#include <opencv2/core/cvstd_wrapper.hpp>
#include <opencv2/core/hal/interface.h>
#include <opencv2/core/mat.hpp>
#include <opencv2/core/types.hpp>

namespace {

	using howdy::test::Expect;
	using howdy::test::ExpectNear;

}  // namespace

auto main() -> int {
	bool ok = true;

	howdy::native::VideoConfig const disabled_config{
	    .timeout              = 1,
	    .device_path          = "dummy",
	    .warn_no_device       = false,
	    .max_height           = 1.0F,
	    .frame_width          = 1,
	    .frame_height         = 1,
	    .clahe_enabled        = false,
	    .clahe_clip_limit     = 2.5F,
	    .clahe_tile_grid_size = 4,
	    .dark_threshold       = 50.0F,
	    .force_mjpeg          = false,
	    .exposure             = -1,
	    .device_fps           = 30,
	    .rotate               = 0,
	};
	auto disabled_clahe = howdy::native::MakeClahe(disabled_config);
	ok &= Expect(disabled_clahe.empty(), "disabled CLAHE does not allocate processor");

	cv::Mat    disabled_frame(8, 8, CV_8UC1, cv::Scalar(32));
	const auto disabled_before = disabled_frame.clone();
	howdy::native::ApplyClaheIfEnabled(disabled_frame, disabled_config, disabled_clahe);
	ok &= Expect(cv::countNonZero(disabled_frame != disabled_before) == 0,
	             "disabled CLAHE leaves frame unchanged");

	howdy::native::VideoConfig const enabled_config{
	    .timeout              = 1,
	    .device_path          = "dummy",
	    .warn_no_device       = false,
	    .max_height           = 1.0F,
	    .frame_width          = 1,
	    .frame_height         = 1,
	    .clahe_enabled        = true,
	    .clahe_clip_limit     = 2.5F,
	    .clahe_tile_grid_size = 4,
	    .dark_threshold       = 50.0F,
	    .force_mjpeg          = false,
	    .exposure             = -1,
	    .device_fps           = 30,
	    .rotate               = 0,
	};
	auto enabled_clahe = howdy::native::MakeClahe(enabled_config);
	ok &= Expect(!enabled_clahe.empty(), "enabled CLAHE allocates processor");
	ok &= Expect(enabled_clahe->getClipLimit() == enabled_config.clahe_clip_limit,
	             "CLAHE preserves configured clip limit");
	ok &= Expect(enabled_clahe->getTilesGridSize() == cv::Size(enabled_config.clahe_tile_grid_size,
	                                                           enabled_config.clahe_tile_grid_size),
	             "CLAHE preserves configured tile grid size");

	cv::Mat enabled_frame(8, 8, CV_8UC1);
	for (int row = 0; row < 8; ++row) {
		for (int col = 0; col < 8; ++col) {
			enabled_frame.at<uchar>(row, col) = static_cast<uchar>(32 + row + col);
		}
	}
	const cv::Mat enabled_before = enabled_frame.clone();
	howdy::native::ApplyClaheIfEnabled(enabled_frame, enabled_config, enabled_clahe);
	ok &= Expect(cv::countNonZero(enabled_frame != enabled_before) > 0,
	             "enabled CLAHE changes a low-contrast frame");
	ok &= Expect(enabled_frame.rows == 8 && enabled_frame.cols == 8 &&
	                 enabled_frame.type() == CV_8UC1,
	             "enabled CLAHE preserves frame shape and type");

	cv::Ptr<cv::CLAHE> empty_enabled_clahe;
	cv::Mat            empty_enabled_frame = enabled_before.clone();
	howdy::native::ApplyClaheIfEnabled(empty_enabled_frame, enabled_config, empty_enabled_clahe);
	ok &= Expect(cv::countNonZero(empty_enabled_frame != enabled_before) == 0,
	             "enabled CLAHE with empty processor leaves pixels unchanged");
	ok &= Expect(empty_enabled_frame.rows == 8 && empty_enabled_frame.cols == 8 &&
	                 empty_enabled_frame.type() == CV_8UC1,
	             "enabled CLAHE with empty processor preserves frame shape and type");

	ok &= Expect(
	    howdy::native::ValidateFrame(cv::Mat(), howdy::native::FrameChannelPolicy::kCameraInput) ==
	        howdy::native::FrameValidationStatus::kEmpty,
	    "empty frame validation reports empty");

	const std::array<int, 3> three_d_sizes{2, 2, 2};
	const cv::Mat            three_d_frame(3, three_d_sizes.data(), CV_8UC1, cv::Scalar(0));
	ok &= Expect(
	    howdy::native::ValidateFrame(three_d_frame, howdy::native::FrameChannelPolicy::kGray) ==
	        howdy::native::FrameValidationStatus::kUnsupportedDimensions,
	    "non-empty 3-D frame validation rejects unsupported dimensions");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_32FC1, cv::Scalar(0.0F)),
	                                          howdy::native::FrameChannelPolicy::kGray) ==
	                 howdy::native::FrameValidationStatus::kUnsupportedPixelType,
	             "grayscale validation rejects CV_32FC1");

	const cv::Mat max_boundary_frame(howdy::native::kMaxFrameDimension, 1, CV_8UC1, cv::Scalar(0));
	ok &= Expect(howdy::native::ValidateFrame(max_boundary_frame,
	                                          howdy::native::FrameChannelPolicy::kGray) ==
	                 howdy::native::FrameValidationStatus::kValid,
	             "8192x1 grayscale frame is valid");
	ok &= Expect(
	    howdy::native::ValidateFrame(cv::Mat(howdy::native::kMaxFrameDimension + 1, 1, CV_8UC1),
		                             howdy::native::FrameChannelPolicy::kGray) ==
	        howdy::native::FrameValidationStatus::kOversizedDimensions,
	    "8193x1 grayscale frame is oversized");
	ok &= Expect(
	    howdy::native::ValidateFrame(cv::Mat(1, howdy::native::kMaxFrameDimension + 1, CV_8UC1),
		                             howdy::native::FrameChannelPolicy::kGray) ==
	        howdy::native::FrameValidationStatus::kOversizedDimensions,
	    "1x8193 grayscale frame is oversized");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_8UC1),
	                                          howdy::native::FrameChannelPolicy::kCameraInput) ==
	                 howdy::native::FrameValidationStatus::kValid,
	             "raw validation accepts 1 channel");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_8UC3),
	                                          howdy::native::FrameChannelPolicy::kCameraInput) ==
	                 howdy::native::FrameValidationStatus::kValid,
	             "raw validation accepts 3 channels");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_8UC4),
	                                          howdy::native::FrameChannelPolicy::kCameraInput) ==
	                 howdy::native::FrameValidationStatus::kValid,
	             "raw validation accepts 4 channels");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_8UC2),
	                                          howdy::native::FrameChannelPolicy::kCameraInput) ==
	                 howdy::native::FrameValidationStatus::kUnsupportedChannelCount,
	             "raw validation rejects unsupported channels");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_8UC3),
	                                          howdy::native::FrameChannelPolicy::kGray) ==
	                 howdy::native::FrameValidationStatus::kUnsupportedChannelCount,
	             "grayscale validation rejects 3 channels");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_8UC4),
	                                          howdy::native::FrameChannelPolicy::kGray) ==
	                 howdy::native::FrameValidationStatus::kUnsupportedChannelCount,
	             "grayscale validation rejects 4 channels");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_8UC3),
	                                          howdy::native::FrameChannelPolicy::kBgr) ==
	                 howdy::native::FrameValidationStatus::kValid,
	             "BGR validation accepts 3 channels");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_8UC1),
	                                          howdy::native::FrameChannelPolicy::kBgr) ==
	                 howdy::native::FrameValidationStatus::kUnsupportedChannelCount,
	             "BGR validation rejects 1 channel");
	ok &= Expect(howdy::native::ValidateFrame(cv::Mat(1, 1, CV_8UC4),
	                                          howdy::native::FrameChannelPolicy::kBgr) ==
	                 howdy::native::FrameValidationStatus::kUnsupportedChannelCount,
	             "BGR validation rejects 4 channels");

	const auto empty_brightness = howdy::native::MeasureBrightness(cv::Mat());
	ok &= Expect(empty_brightness.hist_total == 0.0 && empty_brightness.darkness == 100.0F,
	             "empty frame reports zero histogram and full darkness");

	const cv::Mat black_frame(4, 4, CV_8UC1, cv::Scalar(0));
	const auto    black_brightness = howdy::native::MeasureBrightness(black_frame);
	ok &= Expect(black_brightness.hist_total == 16.0 && black_brightness.darkness == 100.0F,
	             "non-empty black frame reports full darkness");
	ok &= Expect(black_brightness.hist_total > 0.0,
	             "non-empty black frame keeps non-zero histogram total");
	ok &= Expect(howdy::native::ClassifyBrightness(black_brightness.hist_total,
	                                               black_brightness.darkness, 30.0F) ==
	                 howdy::native::BrightnessDecision::kBlackFrame,
	             "non-empty black frame is skipped");
	ok &= Expect(black_brightness.bins_percent.at(0) == 100.0F,
	             "black frame fills darkest histogram bin");

	const cv::Mat normal_frame = cv::Mat_<unsigned char>(
	    {4, 4}, {0, 0, 0, 0, 32, 64, 64, 96, 128, 128, 160, 192, 192, 224, 224, 224});
	const auto normal_brightness = howdy::native::MeasureBrightness(normal_frame);
	ok &= ExpectNear(normal_brightness.darkness, 25.0, 0.0001,
	                 "normal frame darkness uses darkest histogram bin");
	constexpr std::array<double, 8> expected_bins{25.0, 6.25, 12.5, 6.25, 12.5, 6.25, 12.5, 18.75};
	for (std::size_t index = 0; index < expected_bins.size(); ++index) {
		ok &= ExpectNear(normal_brightness.bins_percent.at(index), expected_bins.at(index), 0.0001,
		                 "normal frame histogram bin percentage is stable");
	}
	ok &= Expect(howdy::native::ClassifyBrightness(normal_brightness.hist_total,
	                                               normal_brightness.darkness, 30.0F) ==
	                 howdy::native::BrightnessDecision::kProcessFrame,
	             "normal frame below threshold remains processable");
	ok &= Expect(howdy::native::ClassifyBrightness(normal_brightness.hist_total,
	                                               normal_brightness.darkness, 25.0F) ==
	                 howdy::native::BrightnessDecision::kProcessFrame,
	             "brightness at threshold remains processable");
	ok &= Expect(howdy::native::ClassifyBrightness(normal_brightness.hist_total,
	                                               normal_brightness.darkness, 24.9F) ==
	                 howdy::native::BrightnessDecision::kTooDark,
	             "brightness above threshold is too dark");
	ok &= Expect(howdy::native::ClassifyBrightness(0.0, 10.0F, 50.0F) ==
	                 howdy::native::BrightnessDecision::kBlackFrame,
	             "zero histogram is black frame");
	ok &= Expect(howdy::native::ClassifyBrightness(5.0, 100.0F, 50.0F) ==
	                 howdy::native::BrightnessDecision::kBlackFrame,
	             "100 percent darkness is black frame");
	ok &= Expect(howdy::native::ClassifyBrightness(5.0, 100.0F, 100.0F) ==
	                 howdy::native::BrightnessDecision::kBlackFrame,
	             "black frame classification wins at maximum threshold");

	using howdy::native::FrameResizeScale;
	for (const auto rotation : {cv::ROTATE_90_CLOCKWISE, cv::ROTATE_90_COUNTERCLOCKWISE}) {
		ok &= ExpectNear(FrameResizeScale({640, 480}, rotation, 320.0F), 320.0 / 640.0, 0.000001,
		                 "quarter turn caps by original width");
		ok &= Expect(FrameResizeScale({240, 480}, rotation, 320.0F) == 1.0,
		             "quarter turn does not shrink a frame that fits after rotation");
	}
	ok &= ExpectNear(FrameResizeScale({640, 480}, std::nullopt, 320.0F), 320.0 / 480.0, 0.000001,
	                 "landscape resize caps by frame height");
	ok &= ExpectNear(FrameResizeScale({640, 480}, cv::ROTATE_180, 320.0F), 320.0 / 480.0, 0.000001,
	                 "upside-down resize caps by frame height");
	ok &= Expect(FrameResizeScale({340, 340}, std::nullopt, 1024.0F) == 1.0,
	             "resize cap does not upscale small Brio frames");
	ok &= Expect(FrameResizeScale({640, 0}, std::nullopt, 320.0F) == 1.0,
	             "invalid capture height does not force huge upscale");
	ok &= Expect(FrameResizeScale({640, 480}, std::nullopt, -1.0F) == 1.0,
	             "negative resize cap is ignored");
	ok &= Expect(
	    FrameResizeScale({640, 480}, std::nullopt, std::numeric_limits<float>::infinity()) == 1.0,
	    "non-finite resize cap is ignored");

	return ok ? 0 : 1;
}
