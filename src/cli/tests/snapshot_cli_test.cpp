#include "command_catalog/command_invocation.hpp"
#include "config/runtime_config_loader.hpp"
#include "config_schema/runtime_config.hpp"
#include "snapshot/internal.hpp"
#include "test_support.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core/hal/interface.h>
#include <opencv2/core/mat.hpp>
#include <opencv2/core/matx.hpp>
#include <opencv2/core/types.hpp>

namespace {

	using howdy::test::Expect;
	using howdy::test::StreamRedirect;

	struct SnapshotCliTestContext {
		howdy::native::RuntimeConfigLoadResult                  config_result;
		howdy::native::snapshot_internal::SnapshotCaptureResult capture_result;
		howdy::native::snapshot_internal::SnapshotWriteResult   write_result;
		int                                                     load_calls    = 0;
		int                                                     capture_calls = 0;
		int                                                     write_calls   = 0;
		howdy::native::RuntimeConfig                            capture_config;
		howdy::native::RuntimeConfig                            write_config;
		std::vector<cv::Mat>                                    write_frames;
		std::ostringstream                                      output;
		std::ostringstream                                      error;
	};

	auto ValidConfigLoadResult() -> howdy::native::RuntimeConfigLoadResult {
		howdy::native::RuntimeConfig config;
		config.video.dark_threshold = 41.0F;
		config.face.sface_threshold = 0.42F;
		return howdy::native::RuntimeConfigLoadResult{
		    .ok     = true,
		    .status = howdy::native::RuntimeConfigLoadStatus::kOk,
		    .config = config,
		};
	}

	auto InvalidConfigLoadResult() -> howdy::native::RuntimeConfigLoadResult {
		return howdy::native::RuntimeConfigLoadResult{
		    .ok            = false,
		    .status        = howdy::native::RuntimeConfigLoadStatus::kInvalidRuntimeValue,
		    .error_message = "invalid runtime config",
		};
	}

	auto DummyFrames() -> std::vector<cv::Mat> {
		return {
		    cv::Mat(1, 1, CV_8UC3, cv::Scalar(1, 2, 3)),
		    cv::Mat(1, 1, CV_8UC3, cv::Scalar(4, 5, 6)),
		    cv::Mat(1, 1, CV_8UC3, cv::Scalar(7, 8, 9)),
		    cv::Mat(1, 1, CV_8UC3, cv::Scalar(10, 11, 12)),
		};
	}

	auto SuccessfulCaptureResult() -> howdy::native::snapshot_internal::SnapshotCaptureResult {
		return howdy::native::snapshot_internal::SnapshotCaptureResult{
		    .status = howdy::native::snapshot_internal::SnapshotCaptureStatus::kOk,
		    .frames = DummyFrames(),
		};
	}

	auto LoadRuntimeConfigCallback(void *raw_context) -> howdy::native::RuntimeConfigLoadResult {
		auto *context = static_cast<SnapshotCliTestContext *>(raw_context);
		++context->load_calls;
		return context->config_result;
	}

	auto CaptureFramesCallback(void *raw_context, const howdy::native::RuntimeConfig &config)
	    -> howdy::native::snapshot_internal::SnapshotCaptureResult {
		auto *context = static_cast<SnapshotCliTestContext *>(raw_context);
		++context->capture_calls;
		context->capture_config = config;
		return std::move(context->capture_result);
	}

	auto WriteSnapshotCallback(void *raw_context, const std::vector<cv::Mat> &frames,
	                           const howdy::native::RuntimeConfig &config)
	    -> howdy::native::snapshot_internal::SnapshotWriteResult {
		auto *context = static_cast<SnapshotCliTestContext *>(raw_context);
		++context->write_calls;
		context->write_frames = frames;
		context->write_config = config;
		return context->write_result;
	}

	auto TestDependencies(SnapshotCliTestContext &context)
	    -> howdy::native::snapshot_internal::SnapshotDependencies {
		return howdy::native::snapshot_internal::SnapshotDependencies{
		    .context             = &context,
		    .load_runtime_config = LoadRuntimeConfigCallback,
		    .capture_frames      = CaptureFramesCallback,
		    .write_snapshot      = WriteSnapshotCallback,
		};
	}

	auto
	RunSnapshotWithDependencies(howdy::native::snapshot_internal::SnapshotDependencies dependencies,
	                            const howdy::native::CommandInvocation &invocation) -> int {
		return howdy::native::snapshot_internal::SnapshotMainWithDependencies(invocation,
		                                                                      dependencies);
	}

	auto RunSnapshot(SnapshotCliTestContext &context) -> int {
		StreamRedirect const redirect(std::cout, context.output.rdbuf(), std::cerr,
		                              context.error.rdbuf());
		return RunSnapshotWithDependencies(TestDependencies(context), {});
	}

	auto MakeSuccessContext() -> SnapshotCliTestContext {
		SnapshotCliTestContext context;
		context.config_result  = ValidConfigLoadResult();
		context.capture_result = SuccessfulCaptureResult();
		context.write_result   = howdy::native::snapshot_internal::SnapshotWriteResult{
		    .ok   = true,
		    .path = "/tmp/howdy-test/snapshots/test.jpg",
		};
		return context;
	}

	auto InvalidRuntimeConfigStopsBeforeCaptureAndWrite() -> bool {
		auto context          = MakeSuccessContext();
		context.config_result = InvalidConfigLoadResult();

		const int result = RunSnapshot(context);

		bool ok = true;
		ok &= Expect(result == 1, "invalid runtime config returns 1");
		ok &= Expect(context.load_calls == 1, "invalid runtime config loads once");
		ok &= Expect(context.capture_calls == 0, "invalid runtime config skips capture");
		ok &= Expect(context.write_calls == 0, "invalid runtime config skips write");
		ok &= Expect(context.error.str().contains("invalid runtime config"),
		             "invalid runtime config writes config error");
		return ok;
	}

	auto CameraOpenFailureStopsBeforeWrite() -> bool {
		const std::string message = "Camera is not configured; set video.device_path";
		auto              context = MakeSuccessContext();
		context.capture_result    = howdy::native::snapshot_internal::SnapshotCaptureResult{
		    .status        = howdy::native::snapshot_internal::SnapshotCaptureStatus::kOpenError,
		    .error_message = message,
		};

		const int result = RunSnapshot(context);

		bool ok = true;
		ok &= Expect(result == 1, "camera open failure returns 1");
		ok &= Expect(context.load_calls == 1, "camera open failure loads once");
		ok &= Expect(context.capture_calls == 1, "camera open failure captures once");
		ok &= Expect(context.capture_config.video.device_path == "none",
		             "camera open failure uses default unconfigured device");
		ok &= Expect(context.write_calls == 0, "camera open failure skips write");
		ok &= Expect(context.error.str() == message + "\n",
		             "camera open failure writes only concise error");
		return ok;
	}

	auto CameraReadFailureStopsBeforeWrite() -> bool {
		auto context           = MakeSuccessContext();
		context.capture_result = howdy::native::snapshot_internal::SnapshotCaptureResult{
		    .status = howdy::native::snapshot_internal::SnapshotCaptureStatus::kReadError,
		};

		const int result = RunSnapshot(context);

		bool ok = true;
		ok &= Expect(result == 1, "camera read failure returns 1");
		ok &= Expect(context.load_calls == 1, "camera read failure loads once");
		ok &= Expect(context.capture_calls == 1, "camera read failure captures once");
		ok &= Expect(context.write_calls == 0, "camera read failure skips write");
		ok &= Expect(context.error.str().contains("Could not capture a camera frame"),
		             "camera read failure writes read error");
		return ok;
	}

	auto UnexpectedSuccessfulCaptureFrameCountStopsBeforeWrite(std::size_t        frame_count,
	                                                           const std::string &test_name)
	    -> bool {
		auto context = MakeSuccessContext();
		context.capture_result.frames.clear();
		const auto frames = DummyFrames();
		for (std::size_t index = 0; index < frame_count; ++index) {
			context.capture_result.frames.push_back(frames.at(index % frames.size()));
		}

		const int result = RunSnapshot(context);

		bool ok = true;
		ok &= Expect(result == 1, test_name + " returns 1");
		ok &= Expect(context.load_calls == 1, test_name + " loads once");
		ok &= Expect(context.capture_calls == 1, test_name + " captures once");
		ok &= Expect(context.write_calls == 0, test_name + " skips write");
		ok &= Expect(context.error.str().contains(
		                 "Internal error: snapshot capture returned unexpected frame count"),
		             test_name + " writes frame count error");
		return ok;
	}

	auto ZeroFrameSuccessfulCaptureStopsBeforeWrite() -> bool {
		return UnexpectedSuccessfulCaptureFrameCountStopsBeforeWrite(
		    0, "zero-frame successful capture");
	}

	auto ShortSuccessfulCaptureStopsBeforeWrite() -> bool {
		return UnexpectedSuccessfulCaptureFrameCountStopsBeforeWrite(
		    howdy::native::snapshot_internal::kSnapshotFrameCount - 1, "short successful capture");
	}

	auto OversizedSuccessfulCaptureStopsBeforeWrite() -> bool {
		return UnexpectedSuccessfulCaptureFrameCountStopsBeforeWrite(
		    howdy::native::snapshot_internal::kSnapshotFrameCount + 1,
		    "oversized successful capture");
	}

	auto UnknownCaptureStatusFailsClosed() -> bool {
		auto context = MakeSuccessContext();
		context.capture_result.status =
		    std::bit_cast<howdy::native::snapshot_internal::SnapshotCaptureStatus>(
		        std::uint8_t{UINT8_MAX});

		const int result = RunSnapshot(context);

		bool ok = true;
		ok &= Expect(result == 1, "unknown capture status returns 1");
		ok &= Expect(context.load_calls == 1, "unknown capture status loads once");
		ok &= Expect(context.capture_calls == 1, "unknown capture status captures once");
		ok &= Expect(context.write_calls == 0, "unknown capture status skips write");
		ok &=
		    Expect(context.error.str().contains("Internal error: unknown snapshot capture status"),
			       "unknown capture status writes internal error");
		return ok;
	}

	auto EmptyWritePathReturnsError() -> bool {
		auto context         = MakeSuccessContext();
		context.write_result = howdy::native::snapshot_internal::SnapshotWriteResult{
		    .ok = true,
		};

		const int result = RunSnapshot(context);

		bool ok = true;
		ok &= Expect(result == 1, "empty write path returns 1");
		ok &= Expect(context.load_calls == 1, "empty write path loads once");
		ok &= Expect(context.capture_calls == 1, "empty write path captures once");
		ok &= Expect(context.write_calls == 1, "empty write path calls writer once");
		ok &= Expect(context.error.str().contains("Failed to write snapshot"),
		             "empty write path writes snapshot error");
		return ok;
	}

	auto WriteFailureReturnsError() -> bool {
		auto context         = MakeSuccessContext();
		context.write_result = howdy::native::snapshot_internal::SnapshotWriteResult{};

		const int result = RunSnapshot(context);

		bool ok = true;
		ok &= Expect(result == 1, "write failure returns 1");
		ok &= Expect(context.load_calls == 1, "write failure loads once");
		ok &= Expect(context.capture_calls == 1, "write failure captures once");
		ok &= Expect(context.write_calls == 1, "write failure calls writer once");
		ok &= Expect(context.write_frames.size() == 4, "write failure sends four frames to writer");
		ok &= Expect(context.error.str().contains("Failed to write snapshot"),
		             "write failure writes snapshot error");
		return ok;
	}

	auto MissingDependencyCallbacksStopBeforeCallbacks() -> bool {
		bool ok = true;
		{
			auto context                     = MakeSuccessContext();
			auto dependencies                = TestDependencies(context);
			dependencies.load_runtime_config = nullptr;

			const int result = RunSnapshotWithDependencies(dependencies, {});

			ok &= Expect(result == 1, "missing load dependency returns 1");
			ok &= Expect(context.load_calls == 0, "missing load dependency skips load");
			ok &= Expect(context.capture_calls == 0, "missing load dependency skips capture");
			ok &= Expect(context.write_calls == 0, "missing load dependency skips write");
		}
		{
			auto context                = MakeSuccessContext();
			auto dependencies           = TestDependencies(context);
			dependencies.capture_frames = nullptr;

			const int result = RunSnapshotWithDependencies(dependencies, {});

			ok &= Expect(result == 1, "missing capture dependency returns 1");
			ok &= Expect(context.load_calls == 0, "missing capture dependency skips load");
			ok &= Expect(context.capture_calls == 0, "missing capture dependency skips capture");
			ok &= Expect(context.write_calls == 0, "missing capture dependency skips write");
		}
		{
			auto context                = MakeSuccessContext();
			auto dependencies           = TestDependencies(context);
			dependencies.write_snapshot = nullptr;

			const int result = RunSnapshotWithDependencies(dependencies, {});

			ok &= Expect(result == 1, "missing write dependency returns 1");
			ok &= Expect(context.load_calls == 0, "missing write dependency skips load");
			ok &= Expect(context.capture_calls == 0, "missing write dependency skips capture");
			ok &= Expect(context.write_calls == 0, "missing write dependency skips write");
		}
		return ok;
	}

	auto SuccessPrintsGeneratedPath() -> bool {
		auto context = MakeSuccessContext();

		const int result = RunSnapshot(context);

		const auto output_text = context.output.str();
		bool       ok          = true;
		ok &= Expect(result == 0, "successful snapshot returns 0");
		ok &= Expect(context.load_calls == 1, "successful snapshot loads once");
		ok &= Expect(context.capture_calls == 1, "successful snapshot captures once");
		ok &= Expect(context.write_calls == 1, "successful snapshot writes once");
		ok &= Expect(context.capture_config.video.dark_threshold == 41.0F,
		             "capture receives runtime config");
		ok &= Expect(context.write_frames.size() == 4, "writer receives four frames");
		ok &= Expect(context.write_config.video.dark_threshold == 41.0F,
		             "writer receives video runtime config");
		ok &= Expect(context.write_config.face.sface_threshold == 0.42F,
		             "writer receives face runtime config");
		ok &=
		    Expect(output_text.contains("Snapshot saved to"), "successful snapshot prints heading");
		ok &= Expect(output_text.contains("/tmp/howdy-test/snapshots/test.jpg"),
		             "successful snapshot prints fixed path");
		return ok;
	}

	auto ExpectPreparedCapture(const std::string &name, cv::Size input, int type, cv::Size expected)
	    -> bool {
		auto context                  = MakeSuccessContext();
		context.capture_result.frames = {
		    cv::Mat(input, type, cv::Scalar(10, 20, 30, 0)),
		    cv::Mat(input, type, cv::Scalar(40, 50, 60, 64)),
		    cv::Mat(input, type, cv::Scalar(70, 80, 90, 128)),
		    cv::Mat(input, type, cv::Scalar(100, 110, 120, 255)),
		};
		bool ok = Expect(RunSnapshot(context) == 0, name + " returns 0");
		ok &= Expect(context.write_calls == 1, name + " calls writer once");
		const auto &frames = context.write_frames;
		ok &= Expect(frames.size() == 4, name + " sends four frames");
		for (const auto &frame : frames) {
			ok &= Expect(frame.type() == CV_8UC3 && frame.size() == expected,
			             name + " sends correctly sized BGR frames");
		}
		if (ok) {
			const auto first = type == CV_8UC1 ? cv::Vec3b(10, 10, 10) : cv::Vec3b(10, 20, 30);
			const auto last = type == CV_8UC1 ? cv::Vec3b(100, 100, 100) : cv::Vec3b(100, 110, 120);
			ok &= Expect(frames.front().at<cv::Vec3b>(0, 0) == first &&
			                 frames.back().at<cv::Vec3b>(0, 0) == last,
			             name + " preserves frame order and BGR values");
		}
		return ok;
	}

	auto ExpectInvalidCapture(const std::string &name, std::vector<cv::Mat> frames) -> bool {
		auto context                  = MakeSuccessContext();
		context.capture_result.frames = std::move(frames);
		bool ok                       = Expect(RunSnapshot(context) == 1, name + " returns 1");
		ok &= Expect(context.write_calls == 0, name + " skips writer");
		ok &= Expect(context.error.str().contains("Failed to write snapshot"),
		             name + " writes snapshot error");
		return ok;
	}

	auto InvalidCapturedFramesStopBeforeWrite() -> bool {
		bool ok      = true;
		auto frames  = DummyFrames();
		frames.at(1) = cv::Mat{};
		ok &= ExpectInvalidCapture("empty-member", frames);
		frames.at(1) = cv::Mat(2, 1, CV_8UC3);
		ok &= ExpectInvalidCapture("shape-mismatch", frames);
		frames.at(1) = cv::Mat(1, 1, CV_8UC1);
		ok &= ExpectInvalidCapture("type-mismatch", frames);
		ok &= ExpectInvalidCapture("unsupported-channels", {frames.size(), cv::Mat(1, 1, CV_8UC2)});
		ok &= ExpectInvalidCapture("unsupported-depth", {frames.size(), cv::Mat(1, 1, CV_16UC3)});
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = true;
	ok &= InvalidRuntimeConfigStopsBeforeCaptureAndWrite();
	ok &= CameraOpenFailureStopsBeforeWrite();
	ok &= CameraReadFailureStopsBeforeWrite();
	ok &= ZeroFrameSuccessfulCaptureStopsBeforeWrite();
	ok &= ShortSuccessfulCaptureStopsBeforeWrite();
	ok &= OversizedSuccessfulCaptureStopsBeforeWrite();
	ok &= UnknownCaptureStatusFailsClosed();
	ok &= WriteFailureReturnsError();
	ok &= EmptyWritePathReturnsError();
	ok &= MissingDependencyCallbacksStopBeforeCallbacks();
	ok &= SuccessPrintsGeneratedPath();
	ok &= ExpectPreparedCapture("grayscale", {16, 12}, CV_8UC1, {16, 12});
	ok &= ExpectPreparedCapture("BGRA", {16, 12}, CV_8UC4, {16, 12});
	ok &= ExpectPreparedCapture("4K BGR", {3840, 2160}, CV_8UC3, {2048, 1152});
	ok &= InvalidCapturedFramesStopBeforeWrite();
	return ok ? 0 : 1;
}
