#pragma once

#include "config_schema/runtime_config.hpp"
#include "test/internal.hpp"
#include "vision/preview_engine.hpp"

#include <chrono>
#include <functional>

#include <opencv2/core.hpp>

namespace howdy::native::test_cli_internal {

	struct TestPreviewFrameStats {
		int total_frames = 0;
		int fps          = 0;
	};

	using ReadPreviewGrayFrameFn   = bool (*)(void *context, cv::Mat &gray_frame);
	using RestorePreviewExposureFn = void (*)(void *context);
	using PresentPreviewFrameFn    = bool (*)(void                                    *context,
	                                          const howdy::native::PreviewFrameResult &frame_result,
	                                          const TestPreviewFrameStats             &stats);
	using PreviewSlowModeFn        = bool (*)(void *context);
	using PreviewNowFn             = std::chrono::steady_clock::time_point (*)(void *context);
	using PreviewSleepFn           = void (*)(void *context, std::chrono::milliseconds duration);

	struct TestPreviewSessionDependencies {
		void                    *capture_context  = nullptr;
		ReadPreviewGrayFrameFn   read_gray_frame  = nullptr;
		RestorePreviewExposureFn restore_exposure = nullptr;

		void                 *renderer_context = nullptr;
		PresentPreviewFrameFn present          = nullptr;
		PreviewSlowModeFn     slow_mode        = nullptr;

		void          *clock_context = nullptr;
		PreviewNowFn   now           = nullptr;
		void          *sleep_context = nullptr;
		PreviewSleepFn sleep         = nullptr;
	};

	class TestPreviewSession {
	public:
		TestPreviewSession(const howdy::native::VideoConfig &config,
		                   howdy::native::PreviewEngine     &preview_engine,
		                   TestPreviewSessionDependencies    dependencies);

		auto Run(cv::Mat prefetched_gray_frame) -> TestPreviewResult;

	private:
		[[nodiscard]] auto DependenciesValid() const -> bool;

		std::reference_wrapper<const howdy::native::VideoConfig> config_;
		std::reference_wrapper<howdy::native::PreviewEngine>     preview_engine_;
		TestPreviewSessionDependencies                           dependencies_;
	};

	auto RunPreviewSessionWithRetainedFrame(TestPreviewSession &session,
	                                        const cv::Mat      &prefetched_gray_frame)
	    -> TestPreviewResult;
	auto RunPreviewSessionWithRetainedFrame(TestPreviewSession &session,
	                                        cv::Mat           &&prefetched_gray_frame)
	    -> TestPreviewResult = delete;
	auto MapPreviewFrameFailure(const howdy::native::PreviewFrameResult &result)
	    -> TestPreviewResult;

}  // namespace howdy::native::test_cli_internal
