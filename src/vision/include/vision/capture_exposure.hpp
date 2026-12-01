#pragma once

#include "base/best_effort.hpp"
#include "support/capture_device_path.hpp"

#include <expected>

#include <opencv2/core/exception.hpp>
#include <opencv2/videoio.hpp>

namespace howdy::native {

	// What each property write did. Both are best effort: unsupported or disconnected cameras
	// reject them, and capture continues with whatever exposure the device keeps.
	struct ManualExposureResult {
		BestEffortStatus auto_exposure = BestEffortStatus::kNotRun;
		BestEffortStatus exposure      = BestEffortStatus::kNotRun;
	};

	template <typename SetProperty>
	auto ApplyManualExposure(int exposure, SetProperty set_property) -> ManualExposureResult {
		if (exposure == -1) {
			return {};
		}
		// The explicit exposure is still tried when the camera rejects the mode switch.
		return {
		    .auto_exposure = TryBestEffort<cv::Exception>([&set_property] -> void {
			    (void)set_property(cv::CAP_PROP_AUTO_EXPOSURE, 1.0);
		    }),
		    .exposure      = TryBestEffort<cv::Exception>([&set_property, exposure] -> void {
			    (void)set_property(cv::CAP_PROP_EXPOSURE, static_cast<double>(exposure));
		    }),
		};
	}

	template <typename Capture>
	auto
	OpenCaptureWithExposure(Capture                                                        &capture,
	                        const std::expected<VerifiedCaptureDevice, CaptureDeviceError> &device,
	                        int exposure) -> bool {
		if (!capture.Open(device)) {
			return false;
		}
		if (exposure == -1) {
			return true;
		}
		auto const set_property = [&capture](int property, double value) -> bool {
			return capture.Set(property, value);
		};
		ApplyManualExposure(exposure, set_property);
		if (!capture.WarmUp()) {
			return false;
		}
		ApplyManualExposure(exposure, set_property);
		return true;
	}

}  // namespace howdy::native
