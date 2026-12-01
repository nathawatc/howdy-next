#include "base/best_effort.hpp"
#include "support/capture_device_path.hpp"
#include "test_support.hpp"
#include "vision/capture_exposure.hpp"

#include <expected>
#include <string>
#include <vector>

#include <opencv2/core/exception.hpp>
#include <opencv2/videoio.hpp>

namespace {

	struct CaptureBehavior {
		bool open_ok    = true;
		bool warm_up_ok = true;
		bool throw_auto = false;
	};

	class Capture {
	public:
		explicit Capture(CaptureBehavior behavior = {})
		    : behavior_(behavior) {}

		[[nodiscard]] auto Events() const -> const std::vector<std::string> & {
			return events_;
		}

		void AcceptAutoExposure() {
			behavior_.throw_auto = false;
		}

		auto Open([[maybe_unused]] const std::expected<howdy::native::VerifiedCaptureDevice,
		                                               howdy::native::CaptureDeviceError> &device)
		    -> bool {
			events_.emplace_back("open");
			if (!behavior_.open_ok) {
				return false;
			}
			// Production Open() performs its normal first warm-up before returning.
			events_.emplace_back("open-warm-up");
			return true;
		}

		auto Set(int property, double value) -> bool {
			if (property == cv::CAP_PROP_AUTO_EXPOSURE) {
				events_.emplace_back(value == 1.0 ? "auto" : "wrong-auto");
				if (behavior_.throw_auto) {
					throw cv::Exception(cv::Error::StsError, "unsupported", "Set",
					                    "capture_exposure_test.cpp", 1);
				}
			} else {
				events_.emplace_back(property == cv::CAP_PROP_EXPOSURE && value == 42.0
				                         ? "exposure"
										 : "wrong-exposure");
			}
			return true;
		}

		auto WarmUp() -> bool {
			events_.emplace_back("exposure-warm-up");
			return behavior_.warm_up_ok;
		}

		auto Read() -> bool {
			events_.emplace_back("read");
			return true;
		}

	private:
		CaptureBehavior          behavior_;
		std::vector<std::string> events_;
	};

}  // namespace

auto main() -> int {
	const auto device = howdy::native::ResolveCaptureDevice("none");
	using howdy::test::Expect;
	bool ok = true;

	Capture automatic;
	ok &= Expect(howdy::native::OpenCaptureWithExposure(automatic, device, -1),
	             "automatic exposure opens capture");
	ok &= Expect(automatic.Read(), "automatic exposure starts real capture");
	ok &=
	    Expect(automatic.Events() == std::vector<std::string>{"open", "open-warm-up", "read"},
		       "automatic exposure keeps built-in warm-up without manual writes or extra warm-up");

	Capture manual;
	ok &= Expect(howdy::native::OpenCaptureWithExposure(manual, device, 42),
	             "manual exposure opens capture");
	ok &= Expect(manual.Read(), "manual exposure starts real capture");
	ok &= Expect(manual.Events() ==
	                 std::vector<std::string>{
	                     "open",
	                     "open-warm-up",
	                     "auto",
	                     "exposure",
	                     "exposure-warm-up",
	                     "auto",
	                     "exposure",
	                     "read",
	                 },
	             "manual exposure reapplies after second grab and before real capture");

	Capture failed_open({.open_ok = false});
	ok &= Expect(!howdy::native::OpenCaptureWithExposure(failed_open, device, 42),
	             "failed open stops manual exposure");
	ok &= Expect(failed_open.Events() == std::vector<std::string>{"open"},
	             "failed open skips property changes and warm-up");

	Capture failed_warm_up({.warm_up_ok = false});
	ok &= Expect(!howdy::native::OpenCaptureWithExposure(failed_warm_up, device, 42),
	             "manual exposure warm-up failure reaches caller");
	ok &= Expect(failed_warm_up.Events() ==
	                 std::vector<std::string>{
	                     "open",
	                     "open-warm-up",
	                     "auto",
	                     "exposure",
	                     "exposure-warm-up",
	                 },
	             "warm-up failure aborts before second exposure apply");

	Capture rejected_auto({.throw_auto = true});
	ok &= Expect(howdy::native::OpenCaptureWithExposure(rejected_auto, device, 42),
	             "unsupported auto-exposure property is best effort");
	ok &= Expect(rejected_auto.Events() ==
	                 std::vector<std::string>{
	                     "open",
	                     "open-warm-up",
	                     "auto",
	                     "exposure",
	                     "exposure-warm-up",
	                     "auto",
	                     "exposure",
	                 },
	             "explicit exposure is attempted after each auto-exposure exception");

	using howdy::native::BestEffortStatus;
	Capture    status_capture({.throw_auto = true});
	const auto set_property = [&status_capture](int property, double value) -> bool {
		return status_capture.Set(property, value);
	};
	const auto rejected = howdy::native::ApplyManualExposure(42, set_property);
	ok &= Expect(rejected.auto_exposure == BestEffortStatus::kThrew &&
	                 rejected.exposure == BestEffortStatus::kCompleted,
	             "a rejected auto-exposure write is reported while exposure still applies");
	const auto skipped = howdy::native::ApplyManualExposure(-1, set_property);
	ok &= Expect(skipped.auto_exposure == BestEffortStatus::kNotRun &&
	                 skipped.exposure == BestEffortStatus::kNotRun,
	             "automatic exposure writes nothing");
	status_capture.AcceptAutoExposure();
	const auto applied = howdy::native::ApplyManualExposure(42, set_property);
	ok &= Expect(applied.auto_exposure == BestEffortStatus::kCompleted &&
	                 applied.exposure == BestEffortStatus::kCompleted,
	             "accepted writes report completion");

	return ok ? 0 : 1;
}
