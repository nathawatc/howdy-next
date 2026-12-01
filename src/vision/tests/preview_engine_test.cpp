#include "base/face_metric.hpp"
#include "config_schema/runtime_config.hpp"
#include "test_support.hpp"
#include "vision/face_detection.hpp"
#include "vision/face_encoding.hpp"
#include "vision/face_inference.hpp"
#include "vision/face_matching.hpp"
#include "vision/preview_engine.hpp"

#include <chrono>
#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core/hal/interface.h>
#include <opencv2/core/mat.hpp>
#include <opencv2/core/types.hpp>
#include <opencv2/imgproc.hpp>

namespace {

	using howdy::test::Expect;

	struct Context {
		howdy::native::FaceDetectionResult                 detection_result;
		howdy::native::FaceEncodingResult                  encoding_result;
		std::vector<howdy::native::FaceEncodingResult>     encoding_results;
		howdy::native::FaceMatch                           match_result;
		bool                                               invalid_prepared = false;
		std::size_t                                        next_encoding    = 0;
		std::vector<std::chrono::steady_clock::time_point> now_results;
		std::size_t                                        next_now      = 0;
		int                                                prepare_calls = 0;
		int                                                detect_calls  = 0;
		int                                                encode_calls  = 0;
		int                                                match_calls   = 0;
	};

	auto PrepareFrame(void *raw_context, const cv::Mat &frame) -> cv::Mat {
		if (raw_context == nullptr) {
			throw std::logic_error("prepare callback received null context");
		}
		auto &context = *static_cast<Context *>(raw_context);
		context.prepare_calls++;
		if (context.invalid_prepared) {
			return {};
		}
		cv::Mat prepared;
		cv::cvtColor(frame, prepared, cv::COLOR_GRAY2BGR);
		return prepared;
	}

	auto DetectFaces(void *raw_context, [[maybe_unused]] const cv::Mat &frame)
	    -> howdy::native::FaceDetectionResult {
		if (raw_context == nullptr) {
			throw std::logic_error("detect callback received null context");
		}
		auto &context = *static_cast<Context *>(raw_context);
		context.detect_calls++;
		return context.detection_result;
	}

	auto EncodeFace(void *raw_context, [[maybe_unused]] const cv::Mat &frame,
	                [[maybe_unused]] const howdy::native::FaceDetection &detection)
	    -> howdy::native::FaceEncodingResult {
		if (raw_context == nullptr) {
			throw std::logic_error("encode callback received null context");
		}
		auto &context = *static_cast<Context *>(raw_context);
		context.encode_calls++;
		if (!context.encoding_results.empty()) {
			return context.encoding_results.at(context.next_encoding++);
		}
		return context.encoding_result;
	}

	auto MatchFace(void                                                      *raw_context,
	               [[maybe_unused]] const howdy::native::PreparedFaceMatcher &matcher,
	               [[maybe_unused]] std::span<const float> probe) -> howdy::native::FaceMatch {
		if (raw_context == nullptr) {
			throw std::logic_error("match callback received null context");
		}
		auto &context = *static_cast<Context *>(raw_context);
		context.match_calls++;
		return context.match_result;
	}

	auto Now(void *raw_context) -> std::chrono::steady_clock::time_point {
		if (raw_context == nullptr) {
			throw std::logic_error("clock callback received null context");
		}
		auto &context = *static_cast<Context *>(raw_context);
		return context.now_results.at(context.next_now++);
	}

	auto ValidEncoding() -> howdy::native::FaceEncodingResult {
		return {
		    .status        = howdy::native::FaceEncodingStatus::kOk,
		    .encoding      = std::vector<float>(howdy::native::kSfaceEmbeddingSize, 0.25F),
		    .error_message = {},
		};
	}

	auto TestVideoConfig(float dark_threshold = 50.0F) -> howdy::native::VideoConfig {
		howdy::native::VideoConfig config{};
		config.dark_threshold = dark_threshold;
		return config;
	}

	auto MakeContext() -> Context {
		return {
		    .detection_result = {.status = howdy::native::FaceDetectionStatus::kOk},
		    .encoding_result  = ValidEncoding(),
		};
	}

	auto InferenceOperations(Context &context) -> howdy::native::FaceInferenceOperations {
		return {
		    .context       = &context,
		    .prepare_frame = PrepareFrame,
		    .detect_faces  = DetectFaces,
		    .encode_face   = EncodeFace,
		};
	}

	auto MakePreviewDependencies(Context &context) -> howdy::native::PreviewDependencies {
		return {
		    .inference = InferenceOperations(context),
		    .matching  = {.context = &context, .match_face = MatchFace},
		};
	}

	auto MakeEngine(Context &context, float dark_threshold = 99.0F, bool matching_enabled = true)
	    -> howdy::native::PreviewEngine {
		auto const config = TestVideoConfig(dark_threshold);
		return howdy::native::PreviewEngine(
		    config, MakePreviewDependencies(context),
		    howdy::native::PreparedFaceMatcher(
		        {std::vector<float>(howdy::native::kSfaceEmbeddingSize, 0.25F)},
		        howdy::native::FaceMetric::kCosine, 0.5F),
		    1, matching_enabled);
	}

	auto Face() -> howdy::native::FaceDetection {
		return {.box = cv::Rect2f(1.0F, 2.0F, 3.0F, 4.0F), .confidence = 0.9F};
	}

	auto InvalidAndDarkFramesStopBeforeInference() -> bool {
		auto       context = MakeContext();
		auto       engine  = MakeEngine(context);
		const auto empty   = engine.ProcessGrayFrame({});
		const auto invalid = engine.ProcessGrayFrame(cv::Mat(4, 4, CV_8UC3));
		const auto black   = engine.ProcessGrayFrame(cv::Mat::zeros(8, 8, CV_8UC1));
		bool       ok      = true;
		ok &= Expect(empty.status == howdy::native::PreviewFrameStatus::kInvalidFrame,
		             "empty frame is invalid");
		ok &= Expect(invalid.status == howdy::native::PreviewFrameStatus::kInvalidFrame,
		             "non-gray frame is invalid");
		ok &= Expect(black.status == howdy::native::PreviewFrameStatus::kBlackFrame,
		             "zero frame is black");
		ok &= Expect(context.prepare_calls == 0 && context.detect_calls == 0,
		             "invalid and black frames skip inference");
		return ok;
	}

	auto TooDarkFrameIsDistinct() -> bool {
		auto    context = MakeContext();
		auto    engine  = MakeEngine(context, 40.0F);
		cv::Mat frame(8, 8, CV_8UC1, cv::Scalar(40));
		frame.rowRange(0, 4).setTo(0);
		const auto result = engine.ProcessGrayFrame(std::move(frame));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kTooDark,
		              "non-black dark frame is too dark") &&
		       Expect(context.detect_calls == 0, "too-dark frame skips detector");
	}

	auto NoFaceIsSuccessfulDetection() -> bool {
		auto       context = MakeContext();
		auto       engine  = MakeEngine(context);
		const auto result  = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kNoFace,
		              "zero detections report no face") &&
		       Expect(context.detect_calls == 1 && context.encode_calls == 0,
		              "no face stops before encoder");
	}

	auto MatchingStatesPreservePayload() -> bool {
		auto context                        = MakeContext();
		context.detection_result.detections = {Face()};
		context.match_result                = {.index = 0, .score = 0.812F, .accepted = false};
		auto engine                         = MakeEngine(context);
		auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		bool ok     = true;
		ok &= Expect(result.status == howdy::native::PreviewFrameStatus::kUnmatchedFace,
		             "rejected match reports unmatched face");
		ok &= Expect(result.faces.size() == 1 && result.faces.at(0).matching_attempted &&
		                 result.faces.at(0).match.score == 0.812F,
		             "unmatched face preserves score");

		context.match_result = {.index = 0, .score = 0.923F, .accepted = true};
		result               = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		ok &= Expect(result.status == howdy::native::PreviewFrameStatus::kMatchedFace,
		             "accepted match reports matched face");
		ok &=
		    Expect(result.faces.at(0).match.index == 0 && result.faces.at(0).match.score == 0.923F,
			       "matched face preserves model index and score for label rendering");
		return ok;
	}

	auto NormalInferenceReportsInferenceTime() -> bool {
		auto context                        = MakeContext();
		context.detection_result.detections = {Face()};
		const auto start                    = std::chrono::steady_clock::time_point{};
		context.now_results                 = {start, start + std::chrono::milliseconds(37)};
		auto dependencies                   = MakePreviewDependencies(context);
		dependencies.clock_context          = &context;
		dependencies.now                    = Now;
		auto const                   config = TestVideoConfig();
		howdy::native::PreviewEngine engine(
		    config, dependencies,
		    howdy::native::PreparedFaceMatcher(
		        {std::vector<float>(howdy::native::kSfaceEmbeddingSize, 0.25F)},
		        howdy::native::FaceMetric::kCosine, 0.5F),
		    1, true);
		const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kUnmatchedFace,
		              "normal inference completes") &&
		       Expect(result.inference_time == std::chrono::milliseconds(37),
		              "normal inference reports deterministic inference time") &&
		       Expect(context.next_now == 2,
		              "normal inference reads clock at inference boundaries") &&
		       Expect(context.prepare_calls == 1 && context.detect_calls == 1 &&
		                  context.encode_calls == 1 && context.match_calls == 1,
		              "inference timing covers full inference path");
	}

	auto DetectionFailureDoesNotDegrade() -> bool {
		auto context             = MakeContext();
		context.detection_result = {
		    .status        = howdy::native::FaceDetectionStatus::kInferenceError,
		    .error_message = "detector failed",
		};
		auto       engine = MakeEngine(context);
		const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kDetectionFailed,
		              "detector failure remains explicit") &&
		       Expect(result.error_message == "detector failed", "detector diagnostic preserved") &&
		       Expect(context.encode_calls == 0 && context.match_calls == 0,
		              "detector failure skips encoder and matcher");
	}

	auto EmptyDetectionFailureGetsFallbackDiagnostic() -> bool {
		auto context             = MakeContext();
		context.detection_result = {
		    .status        = howdy::native::FaceDetectionStatus::kInferenceError,
		    .error_message = {},
		};
		auto       engine = MakeEngine(context);
		const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kDetectionFailed,
		              "empty detector failure remains explicit") &&
		       Expect(result.error_message == "Face detection failed",
		              "empty detector failure gets stable diagnostic") &&
		       Expect(context.encode_calls == 0 && context.match_calls == 0,
		              "empty detector failure skips encoder and matcher");
	}

	auto InvalidPreparedFrameStopsBeforeDetector() -> bool {
		auto context             = MakeContext();
		context.invalid_prepared = true;
		auto       engine        = MakeEngine(context);
		const auto result        = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kDetectionFailed,
		              "invalid prepared frame reports detection failure") &&
		       Expect(!result.error_message.empty(), "invalid prepared frame gets diagnostic") &&
		       Expect(context.detect_calls == 0 && context.encode_calls == 0 &&
		                  context.match_calls == 0,
		              "invalid prepared frame skips detector, encoder, and matcher");
	}

	auto EncodingFailureDoesNotMatch() -> bool {
		auto context                        = MakeContext();
		context.detection_result.detections = {Face()};
		context.encoding_result             = {
		    .status        = howdy::native::FaceEncodingStatus::kInferenceError,
		    .error_message = "encoder failed",
		};
		auto       engine = MakeEngine(context);
		const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kEncodingFailed,
		              "encoder failure remains explicit") &&
		       Expect(result.error_message == "encoder failed", "encoder diagnostic preserved") &&
		       Expect(result.faces.size() == 1 &&
		                  result.faces.at(0).status ==
		                      howdy::native::PreviewFaceStatus::kEncodingFailed,
		              "encoder failure remains attached to face") &&
		       Expect(context.match_calls == 0, "encoder failure skips matcher");
	}

	auto FirstFaceEncodingFailurePreservesSecondMatch() -> bool {
		auto context                        = MakeContext();
		context.detection_result.detections = {Face(), Face()};
		context.match_result                = {.index = 0, .score = 0.91F, .accepted = true};
		context.encoding_results            = {
		    {
		        .status        = howdy::native::FaceEncodingStatus::kInferenceError,
		        .error_message = "first encoder failed",
		    },
		    ValidEncoding(),
		};
		auto       engine = MakeEngine(context);
		const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kMatchedFace,
		              "second face match determines frame status") &&
		       Expect(context.encode_calls == 2, "encoding continues after first face failure") &&
		       Expect(context.match_calls == 1, "matcher runs for successfully encoded face") &&
		       Expect(result.faces.size() == 2 &&
		                  result.faces.at(0).status ==
		                      howdy::native::PreviewFaceStatus::kEncodingFailed &&
		                  result.faces.at(1).status == howdy::native::PreviewFaceStatus::kMatched &&
		                  result.faces.at(1).match.accepted,
		              "failed first face and matched second face remain visible");
	}

	auto AllFaceEncodingsFailWithoutMatching() -> bool {
		auto context                        = MakeContext();
		context.detection_result.detections = {Face(), Face()};
		context.encoding_results            = {
		    {
		        .status        = howdy::native::FaceEncodingStatus::kInferenceError,
		        .error_message = "first encoder failed",
		    },
		    {
		        .status        = howdy::native::FaceEncodingStatus::kInferenceError,
		        .error_message = "second encoder failed",
		    },
		};
		auto       engine = MakeEngine(context);
		const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kEncodingFailed,
		              "all encoding failures remain explicit") &&
		       Expect(result.error_message == "first encoder failed",
		              "all encoding failures preserve first diagnostic") &&
		       Expect(context.encode_calls == 2, "all detected faces attempt encoding") &&
		       Expect(context.match_calls == 0, "all encoding failures skip matching") &&
		       Expect(result.faces.size() == 2 &&
		                  result.faces.at(0).status ==
		                      howdy::native::PreviewFaceStatus::kEncodingFailed &&
		                  result.faces.at(1).status ==
		                      howdy::native::PreviewFaceStatus::kEncodingFailed,
		              "all failed faces retain per-face state");
	}

	auto MalformedSuccessEncodingDoesNotMatch() -> bool {
		auto context                        = MakeContext();
		context.detection_result.detections = {Face()};
		context.encoding_result             = {
		    .status        = howdy::native::FaceEncodingStatus::kOk,
		    .encoding      = {0.25F},
		    .error_message = {},
		};
		auto       engine = MakeEngine(context);
		const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kEncodingFailed,
		              "malformed claimed-success encoding fails") &&
		       Expect(result.error_message == "Face encoding returned invalid embedding",
		              "malformed encoding gets diagnostic") &&
		       Expect(context.match_calls == 0, "malformed encoding skips matcher");
	}

	auto MatchingDisabledReportsDetectedFaces() -> bool {
		auto context                        = MakeContext();
		context.detection_result.detections = {Face()};
		auto const                   config = TestVideoConfig();
		howdy::native::PreviewEngine engine(config,
		                                    {
		                                        .inference =
		                                            {
		                                                .context       = &context,
		                                                .prepare_frame = PrepareFrame,
		                                                .detect_faces  = DetectFaces,
		                                            },
		                                    },
		                                    {}, 0, false);
		const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
		return Expect(result.status == howdy::native::PreviewFrameStatus::kFacesDetected,
		              "matching-disabled face gets detected-only status") &&
		       Expect(result.faces.size() == 1 && !result.faces.at(0).matching_attempted,
		              "detected-only face records no matching attempt") &&
		       Expect(context.encode_calls == 0 && context.match_calls == 0,
		              "matching-disabled face skips encoder and matcher");
	}

	auto InvalidAcceptedMatchResultsFailClosed() -> bool {
		auto const run_invalid_match = [](howdy::native::FaceMatch match,
		                                  const std::string       &subject) -> bool {
			auto context                        = MakeContext();
			context.detection_result.detections = {Face()};
			context.match_result                = match;
			auto       engine                   = MakeEngine(context);
			const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
			return Expect(result.status == howdy::native::PreviewFrameStatus::kInvalidMatchResult,
			              subject + " returns invalid match result") &&
			       Expect(result.error_message == "Face matcher returned invalid match result",
			              subject + " returns stable diagnostic") &&
			       Expect(result.faces.empty(), subject + " exposes no UI-facing model index");
		};

		bool ok = true;
		ok &= run_invalid_match({.index = -1, .score = 0.9F, .accepted = true},
		                        "negative accepted index");
		ok &= run_invalid_match({.index = 1, .score = 0.9F, .accepted = true},
		                        "accepted index at model count");
		ok &= run_invalid_match(
		    {.index = 0, .score = std::numeric_limits<float>::quiet_NaN(), .accepted = true},
		    "accepted NaN score");
		ok &= run_invalid_match(
		    {.index = 0, .score = std::numeric_limits<float>::infinity(), .accepted = true},
		    "accepted infinite score");
		return ok;
	}

	auto InvalidDependencyMatrixFailsClosed() -> bool {
		auto const run_missing_dependency = [](auto               clear_dependency,
		                                       const std::string &subject) -> auto {
			auto context      = MakeContext();
			auto dependencies = MakePreviewDependencies(context);
			clear_dependency(dependencies);
			auto const                   config = TestVideoConfig();
			howdy::native::PreviewEngine engine(config, dependencies, {}, 0, true);
			const auto result = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
			return Expect(result.status == howdy::native::PreviewFrameStatus::kInvalidDependencies,
			              subject + " returns invalid dependencies") &&
			       Expect(result.error_message ==
			                  "Internal error: missing preview inference dependency",
			              subject + " returns stable diagnostic") &&
			       Expect(context.prepare_calls == 0 && context.detect_calls == 0 &&
			                  context.encode_calls == 0 && context.match_calls == 0,
			              subject + " invokes no callback");
		};

		bool ok = true;
		ok &= run_missing_dependency(
		    [](auto &dependencies) -> auto {
			    dependencies.inference.context = nullptr;
		    },
		    "null context");
		ok &= run_missing_dependency(
		    [](auto &dependencies) -> auto {
			    dependencies.inference.prepare_frame = nullptr;
		    },
		    "null prepare callback");
		ok &= run_missing_dependency(
		    [](auto &dependencies) -> auto {
			    dependencies.inference.detect_faces = nullptr;
		    },
		    "null detect callback");
		ok &= run_missing_dependency(
		    [](auto &dependencies) -> auto {
			    dependencies.inference.encode_face = nullptr;
		    },
		    "null encode callback");
		ok &= run_missing_dependency(
		    [](auto &dependencies) -> auto {
			    dependencies.matching.match_face = nullptr;
		    },
		    "null match callback");
		ok &= run_missing_dependency(
		    [](auto &dependencies) -> auto {
			    dependencies.now = nullptr;
		    },
		    "null clock callback");
		return ok;
	}

	auto PreparedMatchingReusedAcrossFrames() -> bool {
		bool ok = true;
		for (const auto metric : {
		         howdy::native::FaceMetric::kCosine,
		         howdy::native::FaceMetric::kL2,
		         howdy::native::FaceMetric::kL2Norm,
		     }) {
			auto context                        = MakeContext();
			context.detection_result.detections = {Face()};
			howdy::native::PreviewEngine engine(
			    TestVideoConfig(), {.inference = InferenceOperations(context)},
			    howdy::native::PreparedFaceMatcher({context.encoding_result.encoding}, metric,
				                                   0.5F),
			    1, true);
			for (int frame = 0; frame < 2; ++frame) {
				const auto result =
				    engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(255)));
				ok &= Expect(result.status == howdy::native::PreviewFrameStatus::kMatchedFace &&
				                 result.faces.at(0).match.index == 0,
				             "preview reuses real prepared matcher across frames and metrics");
			}
			ok &= Expect(context.match_calls == 0,
			             "preview matching is independent of inference callbacks");
		}
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = true;
	ok &= InvalidAndDarkFramesStopBeforeInference();
	ok &= TooDarkFrameIsDistinct();
	ok &= NoFaceIsSuccessfulDetection();
	ok &= MatchingStatesPreservePayload();
	ok &= NormalInferenceReportsInferenceTime();
	ok &= DetectionFailureDoesNotDegrade();
	ok &= EmptyDetectionFailureGetsFallbackDiagnostic();
	ok &= InvalidPreparedFrameStopsBeforeDetector();
	ok &= EncodingFailureDoesNotMatch();
	ok &= FirstFaceEncodingFailurePreservesSecondMatch();
	ok &= AllFaceEncodingsFailWithoutMatching();
	ok &= MalformedSuccessEncodingDoesNotMatch();
	ok &= MatchingDisabledReportsDetectedFaces();
	ok &= InvalidAcceptedMatchResultsFailClosed();
	ok &= InvalidDependencyMatrixFailsClosed();
	ok &= PreparedMatchingReusedAcrossFrames();
	return ok ? 0 : 1;
}
