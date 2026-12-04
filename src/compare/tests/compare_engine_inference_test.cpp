#include "base/face_metric.hpp"
#include "compare_privileges_testing/forge_proofs.hpp"
#include "compare_test/compare_engine_test_support.hpp"
#include "engine.hpp"
#include "test_support.hpp"
#include "vision/face_detection.hpp"
#include "vision/face_encoding.hpp"
#include "vision/face_inference.hpp"
#include "vision/face_matching.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <semaphore>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <opencv2/core/hal/interface.h>
#include <opencv2/core/mat.hpp>
#include <opencv2/core/types.hpp>

namespace {

	using howdy::test::Expect;
	using howdy::test::compare_engine::ExpectNear;
	using howdy::test::compare_engine::MakeVideoConfig;

	auto CallbackCallsWithoutContext() -> int & {
		static int calls = 0;
		return calls;
	}

	auto MakeEncoding(float value) -> std::vector<float> {
		return std::vector<float>(howdy::native::kSfaceEmbeddingSize, value);
	}

	struct FakeInferenceContext {
		int prepare_calls = 0;
		int detect_calls  = 0;
		int encode_calls  = 0;
		int match_calls   = 0;

		cv::Mat                                          prepared_frame;
		howdy::native::FaceDetectionResult               detection_result;
		std::vector<std::vector<float>>                  encoded_results;
		std::vector<howdy::native::FaceEncodingResult>   encoding_results;
		std::vector<howdy::native::FaceMatch>            match_results;
		std::string                                      encoding_error_message;
		std::optional<howdy::native::FaceEncodingResult> forced_encoding_result;
		std::atomic<bool>                               *warm_active         = nullptr;
		std::binary_semaphore                           *encoding_started    = nullptr;
		bool                                             encoded_during_warm = false;

		std::vector<howdy::native::FaceDetection>    encoded_faces;
		std::vector<std::vector<std::vector<float>>> received_known;
		std::vector<std::vector<float>>              received_probes;
		std::size_t                                  next_encoding = 0;
		std::size_t                                  next_match    = 0;
	};

	auto PrepareFrame(void *opaque, [[maybe_unused]] const cv::Mat &frame) -> cv::Mat {
		if (opaque == nullptr) {
			CallbackCallsWithoutContext()++;
			return {};
		}
		auto &context = *static_cast<FakeInferenceContext *>(opaque);
		context.prepare_calls++;
		return context.prepared_frame;
	}

	auto DetectFaces(void *opaque, [[maybe_unused]] const cv::Mat &frame)
	    -> howdy::native::FaceDetectionResult {
		if (opaque == nullptr) {
			CallbackCallsWithoutContext()++;
			return {};
		}
		auto &context = *static_cast<FakeInferenceContext *>(opaque);
		context.detect_calls++;
		return context.detection_result;
	}

	auto EncodeFace(void *opaque, [[maybe_unused]] const cv::Mat &frame,
	                const howdy::native::FaceDetection &face) -> howdy::native::FaceEncodingResult {
		if (opaque == nullptr) {
			CallbackCallsWithoutContext()++;
			return {
			    .status        = howdy::native::FaceEncodingStatus::kInferenceError,
			    .error_message = "missing context",
			};
		}
		auto &context = *static_cast<FakeInferenceContext *>(opaque);
		if (context.warm_active != nullptr) {
			context.encoded_during_warm |= context.warm_active->load();
		}
		if (context.encoding_started != nullptr && context.encode_calls == 0) {
			context.encoding_started->release();
		}
		context.encode_calls++;
		context.encoded_faces.push_back(face);
		if (context.forced_encoding_result.has_value()) {
			return *context.forced_encoding_result;
		}
		if (!context.encoding_results.empty()) {
			return context.encoding_results.at(context.next_encoding++);
		}
		if (!context.encoding_error_message.empty()) {
			return {
			    .status        = howdy::native::FaceEncodingStatus::kInferenceError,
			    .error_message = context.encoding_error_message,
			};
		}
		return {
		    .status        = howdy::native::FaceEncodingStatus::kOk,
		    .encoding      = context.encoded_results.at(context.next_encoding++),
		    .error_message = {},
		};
	}

	auto MatchFace(void *opaque, const howdy::native::PreparedFaceMatcher &matcher,
	               std::span<const float> probe) -> howdy::native::FaceMatch {
		if (opaque == nullptr) {
			CallbackCallsWithoutContext()++;
			return {};
		}
		auto &context = *static_cast<FakeInferenceContext *>(opaque);
		context.match_calls++;
		context.received_known.emplace_back(matcher.Candidates().begin(),
		                                    matcher.Candidates().end());
		context.received_probes.emplace_back(probe.begin(), probe.end());
		return context.match_results.at(context.next_match++);
	}

	auto MakeInferenceOperations(FakeInferenceContext &context)
	    -> howdy::native::FaceInferenceOperations {
		return {
		    .context       = &context,
		    .prepare_frame = PrepareFrame,
		    .detect_faces  = DetectFaces,
		    .encode_face   = EncodeFace,
		};
	}

	auto MakeDetection(float x) -> howdy::native::FaceDetection {
		return {
		    .box        = cv::Rect2f(x, 2.0F, 10.0F, 12.0F),
		    .landmarks  = {},
		    .confidence = 0.95F,
		};
	}

	auto SameDetection(const howdy::native::FaceDetection &actual,
	                   const howdy::native::FaceDetection &expected) -> bool {
		return actual.box == expected.box && actual.landmarks == expected.landmarks &&
		       actual.confidence == expected.confidence;
	}

	auto TestAsyncWarmFence() -> bool {
		std::atomic<bool>     warm_active{true};
		std::binary_semaphore warm_started{0};
		std::binary_semaphore allow_warm_finish{0};
		std::binary_semaphore join_started{0};
		std::binary_semaphore encoding_started{0};
		std::jthread          warm_worker([&] -> void {
			warm_started.release();
			allow_warm_finish.acquire();
			warm_active = false;
		});
		warm_started.acquire();

		FakeInferenceContext context{
		    .prepared_frame   = cv::Mat(8, 8, CV_8UC3, cv::Scalar(128, 128, 128)),
		    .detection_result = {.status = howdy::native::FaceDetectionStatus::kOk},
		    .encoded_results  = {MakeEncoding(0.1F), MakeEncoding(0.2F), MakeEncoding(0.3F)},
		    .match_results    = {{.accepted = false}, {.accepted = false}, {.accepted = false}},
		    .warm_active      = &warm_active,
		    .encoding_started = &encoding_started,
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(40.0F), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher({MakeEncoding(0.5F)},
			                                   howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		int                   fence_calls         = 0;
		std::function<void()> before_first_encode = [&] -> void {
			++fence_calls;
			join_started.release();
			warm_worker.join();
		};

		bool          ok    = true;
		const auto    black = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(0)), 1);
		const cv::Mat dark(8, 8, CV_8UC1, cv::Scalar(64));
		dark.rowRange(0, 4).setTo(cv::Scalar(0));
		const auto dark_result = engine.ProcessGrayFrame(dark, 2);
		const auto bright  = engine.ProcessGrayFrame(cv::Mat(8, 8, CV_8UC1, cv::Scalar(128)), 3);
		const auto no_face = engine.ProcessFaceFrame(bright.working_frame, &before_first_encode);
		ok &= Expect(black.status == howdy::native::CompareFrameStatus::kBlackFrame &&
		                 dark_result.status == howdy::native::CompareFrameStatus::kTooDark &&
		                 bright.status == howdy::native::CompareFrameStatus::kReady &&
		                 no_face.status == howdy::native::CompareInferenceStatus::kNoMatch &&
		                 context.prepare_calls == 1 && context.detect_calls == 1 &&
		                 context.encode_calls == 0 && warm_active && before_first_encode &&
		                 fence_calls == 0,
		             "black, dark, preprocessing, and YuNet/no-face work skip SFace wait");

		context.detection_result.detections = {MakeDetection(1.0F), MakeDetection(20.0F)};
		bool         reached_join           = false;
		bool         encoded_early          = false;
		std::jthread release_worker([&] -> void {
			reached_join = join_started.try_acquire_for(std::chrono::seconds(2));
			if (reached_join) {
				encoded_early = encoding_started.try_acquire_for(std::chrono::milliseconds(30));
			}
			allow_warm_finish.release();
		});
		const auto   first_faces =
		    engine.ProcessFaceFrame(bright.working_frame, &before_first_encode);
		release_worker.join();
		ok &= Expect(reached_join && !encoded_early &&
		                 first_faces.status == howdy::native::CompareInferenceStatus::kNoMatch &&
		                 context.encode_calls == 2 && !context.encoded_during_warm &&
		                 fence_calls == 1 && !before_first_encode,
		             "first real Encode waits for warm-up; second detection skips fence");

		context.detection_result.detections = {MakeDetection(30.0F)};
		const auto later = engine.ProcessFaceFrame(bright.working_frame, &before_first_encode);
		ok &= Expect(later.status == howdy::native::CompareInferenceStatus::kNoMatch &&
		                 context.encode_calls == 3 && fence_calls == 1,
		             "later frame encodes without another warm-up synchronization");
		return ok;
	}

}  // namespace

auto RunCompareEngineInferenceTests() -> bool {
	bool ok = TestAsyncWarmFence();

	const std::vector<std::vector<float>> known = {
	    {1.0F, 2.0F},
	    {3.0F, 4.0F},
	};
	const cv::Mat working_frame(2, 2, CV_8UC1, cv::Scalar(64));

	{
		FakeInferenceContext context;
		auto                 operations = MakeInferenceOperations(context);
		operations.prepare_frame        = nullptr;
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), operations,
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kInvalidDependencies,
		             "null inference callback is rejected");
		ok &= Expect(context.prepare_calls == 0 && context.detect_calls == 0 &&
		                 context.encode_calls == 0 && context.match_calls == 0,
		             "invalid callback bundle invokes no callbacks");
	}

	{
		FakeInferenceContext const context;
		auto engine = howdy::test::compare_engine::MakeFrameOnlyCompareEngine(MakeVideoConfig());
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kInvalidDependencies,
		             "frame-only engine has no inference dependencies");
		ok &= Expect(context.prepare_calls == 0 && context.detect_calls == 0 &&
		                 context.encode_calls == 0 && context.match_calls == 0,
		             "missing inference dependencies invoke no callbacks");
	}

	{
		FakeInferenceContext context;
		auto                 operations = MakeInferenceOperations(context);
		operations.context              = nullptr;
		CallbackCallsWithoutContext()   = 0;
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), operations,
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kInvalidDependencies,
		             "null inference context is rejected");
		ok &= Expect(CallbackCallsWithoutContext() == 0,
		             "null inference context invokes no callbacks");
		ok &= Expect(context.prepare_calls == 0 && context.detect_calls == 0 &&
		                 context.encode_calls == 0 && context.match_calls == 0,
		             "null inference context leaves fake callback counts unchanged");
	}

	{
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status     = howdy::native::FaceDetectionStatus::kOk,
		            .detections = {MakeDetection(1.0F)},
		        },
		    .forced_encoding_result = howdy::native::FaceEncodingResult{},
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kEncodingFailed,
		             "default empty encoding fails closed");
		ok &= Expect(result.error_message == "Face encoding returned no data",
		             "default empty encoding preserves fallback diagnostic");
		ok &= Expect(context.encode_calls == 1 && context.match_calls == 0,
		             "default empty encoding stops before matching");
	}

	{
		std::vector<howdy::native::FaceEncodingResult> malformed_results;
		malformed_results.push_back({
		    .status        = howdy::native::FaceEncodingStatus::kOk,
		    .encoding      = std::vector<float>(howdy::native::kSfaceEmbeddingSize - 1, 0.25F),
		    .error_message = {},
		});
		auto non_finite = howdy::native::FaceEncodingResult{
		    .status        = howdy::native::FaceEncodingStatus::kOk,
		    .encoding      = MakeEncoding(0.25F),
		    .error_message = {},
		};
		non_finite.encoding.at(0) = std::numeric_limits<float>::quiet_NaN();
		malformed_results.push_back(std::move(non_finite));

		for (const auto &malformed : malformed_results) {
			FakeInferenceContext context{
			    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
			    .detection_result =
			        {
			            .status     = howdy::native::FaceDetectionStatus::kOk,
			            .detections = {MakeDetection(1.0F)},
			        },
			    .forced_encoding_result = malformed,
			};
			howdy::native::CompareEngine engine(
			    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
			    MakeVideoConfig(), MakeInferenceOperations(context),
			    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
			    {.context = &context, .match_face = MatchFace});
			const auto result = engine.ProcessFaceFrame(working_frame);
			ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kEncodingFailed,
			             "malformed claimed-success encoding fails closed");
			ok &= Expect(!result.error_message.empty(),
			             "malformed claimed-success encoding returns diagnostic");
			ok &= Expect(context.encode_calls == 1 && context.match_calls == 0,
			             "malformed claimed-success encoding stops before matching");
		}
	}

	{
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status     = howdy::native::FaceDetectionStatus::kOk,
		            .detections = {MakeDetection(1.0F)},
		        },
		    .encoded_results = {MakeEncoding(0.1F)},
		    .match_results   = {{.index = 1, .score = 0.9F, .accepted = true}},
		};
		std::vector<std::vector<float>> caller_known = {
		    {5.0F, 6.0F},
		    {7.0F, 8.0F},
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(caller_known, howdy::native::FaceMetric::kCosine,
			                                   0.5F),
		    {.context = &context, .match_face = MatchFace});
		caller_known.clear();
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kMatch,
		             "caller mutation does not invalidate engine-owned encodings");
		ok &= Expect(context.received_known.size() == 1 &&
		                 context.received_known.at(0) ==
		                     std::vector<std::vector<float>>({{5.0F, 6.0F}, {7.0F, 8.0F}}),
		             "matcher receives independent copy of original encodings");
	}

	{
		FakeInferenceContext         context;
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kInvalidPreparedFrame,
		             "empty prepared frame is rejected");
		ok &= Expect(result.error_message == "Prepared frame for face detection is empty",
		             "empty prepared frame error is stable");
		ok &= Expect(context.prepare_calls == 1 && context.detect_calls == 0 &&
		                 context.encode_calls == 0 && context.match_calls == 0,
		             "invalid prepared frame stops inference callbacks");
	}

	{
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status        = howdy::native::FaceDetectionStatus::kInferenceError,
		            .error_message = "YuNet inference failed: synthetic failure",
		        },
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kDetectionFailed,
		             "detection failure is classified");
		ok &= Expect(result.error_message == "YuNet inference failed: synthetic failure",
		             "detection failure error is preserved");
		ok &= Expect(context.prepare_calls == 1 && context.detect_calls == 1 &&
		                 context.encode_calls == 0 && context.match_calls == 0,
		             "detection failure stops encoding and matching");
	}

	{
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status     = howdy::native::FaceDetectionStatus::kOk,
		            .detections = {MakeDetection(1.0F)},
		        },
		    .encoding_error_message = "SFace feature extraction failed: synthetic failure",
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kEncodingFailed,
		             "encoding failure aborts inference instead of returning no match");
		ok &= Expect(result.error_message == context.encoding_error_message,
		             "encoding failure error is preserved");
		ok &= Expect(context.encode_calls == 1 && context.match_calls == 0,
		             "encoding failure stops before matching");
	}

	{
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status     = howdy::native::FaceDetectionStatus::kOk,
		            .detections = {MakeDetection(1.0F), MakeDetection(20.0F)},
		        },
		    .encoding_results =
		        {
		            {
		                .status        = howdy::native::FaceEncodingStatus::kInferenceError,
		                .error_message = "First face encoding failed",
		            },
		            {
		                .status        = howdy::native::FaceEncodingStatus::kOk,
		                .encoding      = MakeEncoding(0.3F),
		                .error_message = {},
		            },
		        },
		    .match_results = {{.index = 1, .score = 0.9F, .accepted = true}},
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kMatch,
		             "failed first encoding does not hide matching second face");
		ok &= Expect(result.winning_index == 1, "second face match index is returned");
		ok &= Expect(context.encode_calls == 2 && context.match_calls == 1,
		             "failed first encoding advances to second face and matches once");
	}

	{
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status     = howdy::native::FaceDetectionStatus::kOk,
		            .detections = {MakeDetection(1.0F), MakeDetection(20.0F)},
		        },
		    .encoding_results =
		        {
		            {
		                .status        = howdy::native::FaceEncodingStatus::kInferenceError,
		                .error_message = "First face encoding failed",
		            },
		            {
		                .status        = howdy::native::FaceEncodingStatus::kInvalidOutput,
		                .error_message = "Second face encoding failed",
		            },
		        },
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kEncodingFailed,
		             "all failed encodings return encoding failure");
		ok &= Expect(result.error_message == "First face encoding failed",
		             "all failed encodings preserve first actionable error");
		ok &= Expect(context.encode_calls == 2 && context.match_calls == 0,
		             "all failed encodings skip matching");
	}

	{
		FakeInferenceContext context{
		    .prepared_frame   = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result = {.status = howdy::native::FaceDetectionStatus::kOk},
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kNoMatch,
		             "zero detections return no match");
		ok &= Expect(context.prepare_calls == 1 && context.detect_calls == 1 &&
		                 context.encode_calls == 0 && context.match_calls == 0,
		             "zero detections skip encoding and matching");
	}

	{
		const std::vector<howdy::native::FaceMatch> invalid_matches = {
		    {.index = -1, .score = 0.9F, .accepted = true},
		    {.index = static_cast<int>(known.size()), .score = 0.9F, .accepted = true},
		    {.index = 0, .score = std::numeric_limits<float>::quiet_NaN(), .accepted = true},
		    {.index = 0, .score = std::numeric_limits<float>::infinity(), .accepted = true},
		    {.index = 0, .score = -std::numeric_limits<float>::infinity(), .accepted = true},
		};

		for (const auto &invalid_match : invalid_matches) {
			FakeInferenceContext context{
			    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
			    .detection_result =
			        {
			            .status     = howdy::native::FaceDetectionStatus::kOk,
			            .detections = {MakeDetection(1.0F), MakeDetection(20.0F)},
			        },
			    .encoded_results = {MakeEncoding(0.1F), MakeEncoding(0.3F)},
			    .match_results   = {invalid_match},
			};
			howdy::native::CompareEngine engine(
			    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
			    MakeVideoConfig(), MakeInferenceOperations(context),
			    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
			    {.context = &context, .match_face = MatchFace});
			const auto result = engine.ProcessFaceFrame(working_frame);
			ok &=
			    Expect(result.status == howdy::native::CompareInferenceStatus::kInvalidMatchResult,
				       "invalid accepted matcher result fails closed");
			ok &= Expect(result.error_message == "Face matcher returned invalid match result",
			             "invalid accepted matcher result returns stable diagnostic");
			ok &= Expect(result.winning_index == -1,
			             "invalid accepted matcher result exposes no winner");
			ok &= Expect(result.winning_score == 0.0F,
			             "invalid accepted matcher result exposes no winning score");
			ok &= Expect(context.encode_calls == 1 && context.match_calls == 1,
			             "invalid accepted matcher result stops before later face");
		}
	}

	{
		const auto           first_detection  = MakeDetection(1.0F);
		const auto           second_detection = MakeDetection(20.0F);
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status     = howdy::native::FaceDetectionStatus::kOk,
		            .detections = {first_detection, second_detection},
		        },
		    .encoded_results = {MakeEncoding(0.1F), MakeEncoding(0.3F)},
		    .match_results =
		        {
		            {.index = 0, .score = 0.2F, .accepted = false},
		            {.index = 1, .score = 0.9F, .accepted = true},
		        },
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kMatch,
		             "accepted second detection returns match");
		ok &= Expect(result.winning_index == 1, "second accepted match index is returned");
		ok &= ExpectNear(result.winning_score, 0.9, 0.0001,
		                 "second accepted match score is returned");
		ok &= Expect(context.encode_calls == 2 && context.match_calls == 2,
		             "rejected detection advances to second detection");
		ok &= Expect(context.encoded_faces.size() == 2 &&
		                 SameDetection(context.encoded_faces.at(0), first_detection) &&
		                 SameDetection(context.encoded_faces.at(1), second_detection),
		             "detections are encoded in original order");
		ok &= Expect(context.received_probes.size() == 2 &&
		                 context.received_probes.at(1) == MakeEncoding(0.3F),
		             "second encoding is passed to second match");
	}

	{
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status     = howdy::native::FaceDetectionStatus::kOk,
		            .detections = {MakeDetection(1.0F), MakeDetection(20.0F)},
		        },
		    .encoded_results = {MakeEncoding(0.1F), MakeEncoding(0.3F)},
		    .match_results =
		        {
		            {.index = 0, .score = 0.8F, .accepted = true},
		            {.index = 1, .score = 0.9F, .accepted = true},
		        },
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kMatch,
		             "first accepted detection returns match");
		ok &= Expect(result.winning_index == 0, "first accepted match index is returned");
		ok &=
		    ExpectNear(result.winning_score, 0.8, 0.0001, "first accepted match score is returned");
		ok &= Expect(context.encode_calls == 1 && context.match_calls == 1,
		             "first accepted detection short-circuits inference");
	}

	{
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status     = howdy::native::FaceDetectionStatus::kOk,
		            .detections = {MakeDetection(1.0F), MakeDetection(20.0F)},
		        },
		    .encoded_results = {MakeEncoding(0.1F), MakeEncoding(0.3F)},
		    .match_results =
		        {
		            {
		                .index    = -1,
		                .score    = std::numeric_limits<float>::quiet_NaN(),
		                .accepted = false,
		            },
		            {
		                .index    = -1,
		                .score    = std::numeric_limits<float>::infinity(),
		                .accepted = false,
		            },
		        },
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher(known, howdy::native::FaceMetric::kCosine, 0.5F),
		    {.context = &context, .match_face = MatchFace});
		const auto result = engine.ProcessFaceFrame(working_frame);
		ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kNoMatch,
		             "all rejected detections return no match");
		ok &= Expect(result.winning_index == -1,
		             "rejected matcher results retain negative index behavior");
		ok &= Expect(context.encode_calls == 2 && context.match_calls == 2,
		             "all rejected detections are evaluated");
		ok &= Expect(result.error_message.empty(), "all rejected detections return no error");
	}

	for (const auto metric : {
	         howdy::native::FaceMetric::kCosine,
	         howdy::native::FaceMetric::kL2,
	         howdy::native::FaceMetric::kL2Norm,
	     }) {
		FakeInferenceContext context{
		    .prepared_frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar(32, 64, 96)),
		    .detection_result =
		        {
		            .status     = howdy::native::FaceDetectionStatus::kOk,
		            .detections = {MakeDetection(1.0F)},
		        },
		    .encoded_results = {MakeEncoding(0.25F), MakeEncoding(0.25F)},
		};
		howdy::native::CompareEngine engine(
		    howdy::native::ComparePrivilegeProofTestAccess::ForgeLockdownForTest(),
		    MakeVideoConfig(), MakeInferenceOperations(context),
		    howdy::native::PreparedFaceMatcher({MakeEncoding(-0.25F), MakeEncoding(0.25F)}, metric,
			                                   0.5F));
		for (int frame = 0; frame < 2; ++frame) {
			const auto result = engine.ProcessFaceFrame(working_frame);
			ok &= Expect(result.status == howdy::native::CompareInferenceStatus::kMatch &&
			                 result.winning_index == 1,
			             "compare reuses real prepared matcher across frames and metrics");
		}
		ok &= Expect(context.match_calls == 0, "matching is independent of inference callbacks");
	}

	return ok;
}
