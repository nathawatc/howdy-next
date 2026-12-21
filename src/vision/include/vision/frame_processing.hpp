#pragma once

#include "config_schema/runtime_config.hpp"

#include <array>
#include <cstdint>
#include <optional>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

namespace howdy::native {
	inline constexpr float kBrightnessPercentScale = 100.0F;

	struct BrightnessStats {
		double               hist_total = 0.0;
		float                darkness   = kBrightnessPercentScale;
		std::array<float, 8> bins_percent{};
	};

	enum class BrightnessDecision : std::uint8_t {
		kBlackFrame,
		kTooDark,
		kProcessFrame,
	};

	using FrameRotation = std::optional<cv::RotateFlags>;

	[[nodiscard]] auto MakeClahe(const VideoConfig &config) -> cv::Ptr<cv::CLAHE>;
	void ApplyClaheIfEnabled(cv::Mat &gray, const VideoConfig &config, cv::Ptr<cv::CLAHE> &clahe);
	[[nodiscard]] auto ResolveFrameRotation(const VideoConfig &config, int frame_number)
	    -> FrameRotation;
	[[nodiscard]] auto RotateFrame(const cv::Mat &frame, FrameRotation rotation) -> cv::Mat;
	[[nodiscard]] auto MeasureBrightness(const cv::Mat &gray) -> BrightnessStats;
	[[nodiscard]] auto ClassifyBrightness(double hist_total, float darkness, float dark_threshold)
	    -> BrightnessDecision;
	[[nodiscard]] auto FrameResizeScale(cv::Size frame, FrameRotation rotation, float max_height)
	    -> double;

}  // namespace howdy::native
