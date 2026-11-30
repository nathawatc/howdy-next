#include "cli/test/internal.hpp"
#include "cli/test/preview_session.hpp"
#include "cli_test/test_preview_test_groups.hpp"
#include "config/runtime_config.hpp"
#include "test_support.hpp"
#include "vision/face_detection.hpp"
#include "vision/preview_engine.hpp"

#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/core/hal/interface.h>
#include <opencv2/core/mat.hpp>
#include <opencv2/core/types.hpp>
#include <opencv2/imgproc.hpp>

namespace {

	using howdy::test::Expect;

	namespace test_cli_internal = howdy::native::test_cli_internal;

	struct SessionContext {
		std::vector<cv::Mat>                                  frames;
		std::vector<cv::Mat>                                  presented_frames;
		std::vector<test_cli_internal::TestPreviewFrameStats> presented_stats;
		std::size_t                                           next_frame            = 0;
		int                                                   read_calls            = 0;
		int                                                   present_calls         = 0;
		int                                                   restore_calls         = 0;
		int                                                   restore_calls_at_read = -1;
		int                                                   sleep_calls           = 0;
		std::chrono::milliseconds                             slept_for{0};
		bool                                                  slow_mode       = false;
		int                                                   stop_after      = 1;
		bool                                                  invalid_prepare = false;
		bool                                                  throw_present   = false;
		std::chrono::steady_clock::time_point                 now;
	};

	auto PrepareFrame(void *context, const cv::Mat &gray_frame) -> cv::Mat {
		auto const *session_context = static_cast<SessionContext *>(context);
		if (session_context->invalid_prepare) {
			return {};
		}
		cv::Mat prepared;
		cv::cvtColor(gray_frame, prepared, cv::COLOR_GRAY2BGR);
		return prepared;
	}

	auto DetectFaces(void *context, const cv::Mat &frame) -> howdy::native::FaceDetectionResult {
		(void)context;
		(void)frame;
		return {};
	}

	auto EngineNow(void *context) -> std::chrono::steady_clock::time_point {
		return static_cast<SessionContext *>(context)->now;
	}

	auto ReadGrayFrame(void *context, cv::Mat &gray_frame) -> bool {
		auto *session_context = static_cast<SessionContext *>(context);
		session_context->read_calls++;
		session_context->restore_calls_at_read = session_context->restore_calls;
		if (session_context->next_frame >= session_context->frames.size()) {
			return false;
		}
		gray_frame = session_context->frames.at(session_context->next_frame++).clone();
		return true;
	}

	void RestoreExposure(void *context) {
		static_cast<SessionContext *>(context)->restore_calls++;
	}

	auto PresentFrame(void *context, const howdy::native::PreviewFrameResult &frame_result,
	                  const test_cli_internal::TestPreviewFrameStats &stats) -> bool {
		auto *session_context = static_cast<SessionContext *>(context);
		session_context->present_calls++;
		session_context->presented_stats.push_back(stats);
		session_context->presented_frames.push_back(frame_result.gray_frame.clone());
		if (session_context->throw_present) {
			throw std::runtime_error("presenter failed");
		}
		return session_context->present_calls < session_context->stop_after;
	}

	auto SlowMode(void *context) -> bool {
		return static_cast<SessionContext *>(context)->slow_mode;
	}

	auto SessionNow(void *context) -> std::chrono::steady_clock::time_point {
		return static_cast<SessionContext *>(context)->now;
	}

	void SleepFor(void *context, std::chrono::milliseconds duration) {
		auto *session_context = static_cast<SessionContext *>(context);
		session_context->sleep_calls++;
		session_context->slept_for += duration;
	}

	auto MakeEngine(SessionContext &context, const howdy::native::VideoConfig &config)
	    -> howdy::native::PreviewEngine {
		return {
		    config,
		    {
		        .inference =
		            {
		                .context       = &context,
		                .prepare_frame = PrepareFrame,
		                .detect_faces  = DetectFaces,
		            },
		        .clock_context = &context,
		        .now           = EngineNow,
		    },
		    {},
		    0,
		    false,
		};
	}

	auto MakeDependencies(SessionContext &context)
	    -> test_cli_internal::TestPreviewSessionDependencies {
		return {
		    .capture_context  = &context,
		    .read_gray_frame  = ReadGrayFrame,
		    .restore_exposure = RestoreExposure,
		    .renderer_context = &context,
		    .present          = PresentFrame,
		    .slow_mode        = SlowMode,
		    .clock_context    = &context,
		    .now              = SessionNow,
		    .sleep_context    = &context,
		    .sleep            = SleepFor,
		};
	}

	auto GrayFrame() -> cv::Mat {
		return cv::Mat(8, 8, CV_8UC1, cv::Scalar(128)).clone();
	}

	auto PreviewRotatesPresentedFrames() -> bool {
		const cv::Mat source = cv::Mat_<unsigned char>({2, 3}, {32, 64, 96, 128, 160, 192});
		cv::Mat       clockwise;
		cv::Mat       counterclockwise;
		cv::Mat       upside_down;
		cv::rotate(source, clockwise, cv::ROTATE_90_CLOCKWISE);
		cv::rotate(source, counterclockwise, cv::ROTATE_90_COUNTERCLOCKWISE);
		cv::rotate(source, upside_down, cv::ROTATE_180);
		const std::vector<std::vector<cv::Mat>> expected{
		    {source, source, source},
		    {counterclockwise, clockwise, source},
		    {clockwise, counterclockwise, clockwise},
		    {upside_down, upside_down, upside_down},
		};

		bool ok = true;
		for (int mode = 0; mode <= 3; ++mode) {
			SessionContext context;
			context.frames     = {source, source};
			context.stop_after = 3;
			howdy::native::VideoConfig config{};
			config.exposure                              = -1;
			config.dark_threshold                        = 100.0F;
			config.rotate                                = mode;
			auto                                  engine = MakeEngine(context, config);
			test_cli_internal::TestPreviewSession session(config, engine,
			                                              MakeDependencies(context));
			const auto                            result = session.Run(source);
			ok &=
			    Expect(result.status == test_cli_internal::TestPreviewStatus::kOk &&
				           context.presented_frames.size() == 3,
				       "test preview presents three frames in rotate mode " + std::to_string(mode));
			if (context.presented_frames.size() != 3) {
				continue;
			}
			for (std::size_t index = 0; index < context.presented_frames.size(); ++index) {
				const auto &frame = context.presented_frames.at(index);
				const auto &want  = expected.at(static_cast<std::size_t>(mode)).at(index);
				ok &= Expect(frame.size() == want.size() && cv::countNonZero(frame != want) == 0,
				             "test preview rotate mode " + std::to_string(mode) + " frame " +
				                 std::to_string(index + 1));
			}
		}
		return ok;
	}

	auto FirstFrameQuitRestoresConfiguredExposure() -> bool {
		SessionContext             context;
		howdy::native::VideoConfig config{};
		config.clahe_enabled                         = false;
		config.dark_threshold                        = 100.0F;
		config.exposure                              = 17;
		auto                                  engine = MakeEngine(context, config);
		test_cli_internal::TestPreviewSession session(config, engine, MakeDependencies(context));

		const auto result = session.Run(GrayFrame());

		bool ok = true;
		ok &= Expect(result.status == test_cli_internal::TestPreviewStatus::kOk,
		             "presenter exit returns success");
		ok &= Expect(context.read_calls == 0, "prefetched frame skips camera read");
		ok &= Expect(context.present_calls == 1, "prefetched frame presents once");
		ok &= Expect(context.presented_stats.size() == 1,
		             "prefetched frame records one presentation stat");
		ok &= Expect(context.presented_stats.front().total_frames == 1,
		             "prefetched frame starts frame count at one");
		ok &= Expect(context.sleep_calls == 0, "presenter exit skips slow mode sleep");
		ok &= Expect(context.restore_calls == 1,
		             "first-frame presenter exit restores configured exposure");
		return ok;
	}

	auto RetainedProductionFrameSupportsTwoPreviewRuns() -> bool {
		howdy::native::VideoConfig config{};
		config.clahe_enabled                                = false;
		config.dark_threshold                               = 100.0F;
		auto const                            preview_frame = GrayFrame();
		auto const                            original      = preview_frame.clone();
		SessionContext                        first_context;
		auto                                  first_engine = MakeEngine(first_context, config);
		test_cli_internal::TestPreviewSession first_session(config, first_engine,
		                                                    MakeDependencies(first_context));
		SessionContext                        second_context;
		auto                                  second_engine = MakeEngine(second_context, config);
		test_cli_internal::TestPreviewSession second_session(config, second_engine,
		                                                     MakeDependencies(second_context));

		const auto first_result =
		    test_cli_internal::RunPreviewSessionWithRetainedFrame(first_session, preview_frame);
		const auto second_result =
		    test_cli_internal::RunPreviewSessionWithRetainedFrame(second_session, preview_frame);

		bool ok = true;
		ok &= Expect(first_result.status == test_cli_internal::TestPreviewStatus::kOk,
		             "first retained prefetched frame preview returns success");
		ok &= Expect(second_result.status == test_cli_internal::TestPreviewStatus::kOk,
		             "second retained prefetched frame preview returns success");
		ok &= Expect(first_context.present_calls == 1 && second_context.present_calls == 1,
		             "both sessions present caller-owned prefetched frame");
		ok &= Expect(first_context.read_calls == 0 && second_context.read_calls == 0,
		             "both sessions skip capture read for prefetched frame");
		ok &= Expect(preview_frame.size() == original.size() &&
		                 preview_frame.type() == original.type() &&
		                 cv::countNonZero(preview_frame != original) == 0,
		             "both sessions preserve caller-owned prefetched frame");
		return ok;
	}

	auto DisabledExposureSkipsRestore() -> bool {
		SessionContext             context;
		howdy::native::VideoConfig config{};
		config.clahe_enabled                         = false;
		config.dark_threshold                        = 100.0F;
		config.exposure                              = -1;
		auto                                  engine = MakeEngine(context, config);
		test_cli_internal::TestPreviewSession session(config, engine, MakeDependencies(context));

		const auto result = session.Run(GrayFrame());

		bool ok = true;
		ok &= Expect(result.status == test_cli_internal::TestPreviewStatus::kOk,
		             "disabled exposure presenter exit returns success");
		ok &= Expect(context.restore_calls == 0, "disabled exposure skips restore");
		return ok;
	}

	auto CameraReadFailureAfterPrefetchMapsToCameraError() -> bool {
		SessionContext context;
		context.stop_after = 2;
		howdy::native::VideoConfig config{};
		config.clahe_enabled                         = false;
		config.dark_threshold                        = 100.0F;
		config.exposure                              = 17;
		auto                                  engine = MakeEngine(context, config);
		test_cli_internal::TestPreviewSession session(config, engine, MakeDependencies(context));

		const auto result = session.Run(GrayFrame());

		bool ok = true;
		ok &= Expect(result.status == test_cli_internal::TestPreviewStatus::kCameraReadError,
		             "read failure after prefetch returns camera error");
		ok &= Expect(context.present_calls == 1, "read failure presents prefetched frame once");
		ok &= Expect(context.read_calls == 1, "read failure attempts one subsequent camera read");
		ok &= Expect(context.restore_calls_at_read == 1,
		             "completed prefetched frame restores exposure once");
		ok &= Expect(context.restore_calls == 2,
		             "camera-read failure restores exposure exactly once");
		return ok;
	}

	auto SlowModeSleepsAndRestoresExposureBetweenFrames() -> bool {
		SessionContext context;
		context.frames.push_back(GrayFrame());
		context.slow_mode  = true;
		context.stop_after = 2;
		howdy::native::VideoConfig config{};
		config.clahe_enabled                         = false;
		config.dark_threshold                        = 100.0F;
		config.exposure                              = 17;
		auto                                  engine = MakeEngine(context, config);
		test_cli_internal::TestPreviewSession session(config, engine, MakeDependencies(context));

		const auto result = session.Run(GrayFrame());

		bool ok = true;
		ok &= Expect(result.status == test_cli_internal::TestPreviewStatus::kOk,
		             "second presenter exit returns success");
		ok &= Expect(context.present_calls == 2, "slow mode presents two frames");
		ok &= Expect(context.read_calls == 1, "slow mode reads second frame once");
		ok &= Expect(context.sleep_calls == 1, "slow mode sleeps between frames");
		ok &= Expect(context.slept_for == std::chrono::milliseconds(500),
		             "slow mode fills 500ms frame interval");
		ok &= Expect(context.restore_calls == 2, "exposure restores at both frame boundaries");
		return ok;
	}

	auto InferenceFailureStopsBeforePresenter() -> bool {
		SessionContext context;
		context.invalid_prepare = true;
		howdy::native::VideoConfig config{};
		config.clahe_enabled                         = false;
		config.dark_threshold                        = 100.0F;
		config.exposure                              = 17;
		auto                                  engine = MakeEngine(context, config);
		test_cli_internal::TestPreviewSession session(config, engine, MakeDependencies(context));

		const auto result = session.Run(GrayFrame());

		bool ok = true;
		ok &= Expect(result.status == test_cli_internal::TestPreviewStatus::kFaceModelError,
		             "inference failure returns face model error");
		ok &= Expect(result.error_message.contains("Prepared frame"),
		             "inference failure preserves engine error");
		ok &= Expect(context.present_calls == 0, "inference failure skips presenter");
		ok &=
		    Expect(context.restore_calls == 1, "inference failure restores exposure exactly once");
		return ok;
	}

	auto MissingDependencyFailsClosed() -> bool {
		SessionContext             context;
		howdy::native::VideoConfig config{};
		config.clahe_enabled  = false;
		config.dark_threshold = 100.0F;
		auto engine           = MakeEngine(context, config);
		auto dependencies     = MakeDependencies(context);
		dependencies.present  = nullptr;
		test_cli_internal::TestPreviewSession session(config, engine, dependencies);

		const auto result = session.Run(GrayFrame());

		bool ok = true;
		ok &= Expect(result.status == test_cli_internal::TestPreviewStatus::kFaceModelError,
		             "missing session dependency returns face model error");
		ok &= Expect(result.error_message.contains("missing test preview session dependency"),
		             "missing session dependency writes internal error");
		ok &= Expect(context.present_calls == 0, "missing dependency skips preview work");
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = true;
	ok &= FirstFrameQuitRestoresConfiguredExposure();
	ok &= PreviewRotatesPresentedFrames();
	ok &= RetainedProductionFrameSupportsTwoPreviewRuns();
	ok &= RunTestPreviewRendererTests();
	ok &= DisabledExposureSkipsRestore();
	ok &= CameraReadFailureAfterPrefetchMapsToCameraError();
	ok &= SlowModeSleepsAndRestoresExposureBetweenFrames();
	ok &= InferenceFailureStopsBeforePresenter();
	ok &= MissingDependencyFailsClosed();
	return ok ? 0 : 1;
}
