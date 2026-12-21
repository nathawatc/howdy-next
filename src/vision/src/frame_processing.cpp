#include "vision/frame_processing.hpp"

#include "config_schema/runtime_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include <opencv2/core.hpp>
#include <opencv2/core/cvstd_wrapper.hpp>
#include <opencv2/core/mat.hpp>
#include <opencv2/core/types.hpp>
#include <opencv2/imgproc.hpp>

namespace howdy::native {

	auto MakeClahe(const VideoConfig &config) -> cv::Ptr<cv::CLAHE> {
		if (!config.clahe_enabled) {
			return {};
		}
		return cv::createCLAHE(config.clahe_clip_limit,
		                       cv::Size(config.clahe_tile_grid_size, config.clahe_tile_grid_size));
	}

	void ApplyClaheIfEnabled(cv::Mat &gray, const VideoConfig &config, cv::Ptr<cv::CLAHE> &clahe) {
		if (config.clahe_enabled && !clahe.empty()) {
			clahe->apply(gray, gray);
		}
	}

	auto ResolveFrameRotation(const VideoConfig &config, int frame_number) -> FrameRotation {
		if (config.rotate == 1) {
			if (frame_number % 3 == 1) {
				return cv::ROTATE_90_COUNTERCLOCKWISE;
			}
			if (frame_number % 3 == 2) {
				return cv::ROTATE_90_CLOCKWISE;
			}
		} else if (config.rotate == 2) {
			return frame_number % 2 == 0 ? cv::ROTATE_90_COUNTERCLOCKWISE : cv::ROTATE_90_CLOCKWISE;
		} else if (config.rotate == 3) {
			return cv::ROTATE_180;
		}
		return std::nullopt;
	}

	auto RotateFrame(const cv::Mat &frame, FrameRotation rotation) -> cv::Mat {
		if (!rotation) {
			return frame;
		}
		cv::Mat rotated;
		cv::rotate(frame, rotated, *rotation);
		return rotated;
	}

	auto MeasureBrightness(const cv::Mat &gray) -> BrightnessStats {
		BrightnessStats stats;
		if (gray.empty()) {
			return stats;
		}

		cv::Mat                        hist;
		constexpr std::array<int, 1>   channels{0};
		constexpr std::array<int, 1>   hist_size{8};
		constexpr std::array<float, 2> range{0.0F, 256.0F};
		const float                   *ranges = range.data();
		cv::calcHist(&gray, 1, channels.data(), cv::Mat(), hist, 1, hist_size.data(), &ranges);

		stats.hist_total = cv::sum(hist).val[0];
		if (stats.hist_total != 0.0) {
			stats.darkness = static_cast<float>(hist.at<float>(0) / stats.hist_total *
			                                    static_cast<double>(kBrightnessPercentScale));
		}

		const auto bins_denominator = std::max(static_cast<float>(stats.hist_total), 1.0F);
		int        hist_index       = 0;
		for (auto &bin_percent : stats.bins_percent) {
			bin_percent = hist.at<float>(hist_index) / bins_denominator * kBrightnessPercentScale;
			++hist_index;
		}
		return stats;
	}

	auto ClassifyBrightness(double hist_total, float darkness, float dark_threshold)
	    -> BrightnessDecision {
		if (hist_total == 0.0 || darkness == kBrightnessPercentScale) {
			return BrightnessDecision::kBlackFrame;
		}
		if (darkness > dark_threshold) {
			return BrightnessDecision::kTooDark;
		}
		return BrightnessDecision::kProcessFrame;
	}

	auto FrameResizeScale(cv::Size frame, FrameRotation rotation, float max_height) -> double {
		const bool quarter_turn =
		    rotation == cv::ROTATE_90_CLOCKWISE || rotation == cv::ROTATE_90_COUNTERCLOCKWISE;
		const int    scaling_axis = quarter_turn ? frame.width : frame.height;
		const double height_limit = std::floor(static_cast<double>(max_height));
		if (scaling_axis <= 0 || height_limit <= 0.0) {
			return 1.0;
		}

		const double scale = height_limit / static_cast<double>(scaling_axis);
		if (!std::isfinite(scale) || scale >= 1.0) {
			return 1.0;
		}
		return scale;
	}

}  // namespace howdy::native
