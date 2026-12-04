#include "base/face_metric.hpp"
#include "storage_readiness/user_model_limits.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_test/user_model_codec_test_support.hpp"
#include "test_support.hpp"
#include "user_model_codec/internal.hpp"

#include <array>
#include <atomic>
#include <cstdlib>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <yyjson.h>

namespace {

	class CppAllocationTracker {
	public:
		static void Enable() noexcept {
			Tracking().store(true, std::memory_order_relaxed);
			Detected().store(false, std::memory_order_relaxed);
		}

		static void Disable() noexcept {
			Tracking().store(false, std::memory_order_relaxed);
		}

		static void RecordAllocation() noexcept {
			if (Tracking().load(std::memory_order_relaxed)) {
				Detected().store(true, std::memory_order_relaxed);
			}
		}

		[[nodiscard]] static auto DetectedAllocation() noexcept -> bool {
			return Detected().load(std::memory_order_relaxed);
		}

	private:
		static auto Tracking() noexcept -> std::atomic<bool> & {
			static std::atomic<bool> tracking{false};
			return tracking;
		}

		static auto Detected() noexcept -> std::atomic<bool> & {
			static std::atomic<bool> detected{false};
			return detected;
		}
	};

	class ScopedCppAllocationTracker {
	public:
		ScopedCppAllocationTracker() noexcept {
			CppAllocationTracker::Enable();
		}

		ScopedCppAllocationTracker(const ScopedCppAllocationTracker &)                     = delete;
		auto operator=(const ScopedCppAllocationTracker &) -> ScopedCppAllocationTracker & = delete;
		ScopedCppAllocationTracker(ScopedCppAllocationTracker &&)                          = delete;
		auto operator=(ScopedCppAllocationTracker &&) -> ScopedCppAllocationTracker &      = delete;

		~ScopedCppAllocationTracker() noexcept {
			CppAllocationTracker::Disable();
		}

		[[nodiscard]] static auto AllocationDetected() noexcept -> bool {
			return CppAllocationTracker::DetectedAllocation();
		}
	};

	auto TestDuplicateDirectKey(std::string_view json_object, bool expected_duplicate,
	                            bool verify_no_cpp_allocations, const std::string &label) -> bool {
		using howdy::native::user_model_codec_internal::ExtractModelFields;
		yyjson_doc *doc = yyjson_read(json_object.data(), json_object.size(), 0);
		if (doc == nullptr) {
			return howdy::test::Expect(false, label + ": failed to parse test json");
		}
		yyjson_val *root      = yyjson_doc_get_root(doc);
		bool        duplicate = false;
		bool        no_alloc  = true;
		if (verify_no_cpp_allocations) {
			ScopedCppAllocationTracker const tracker;
			duplicate = ExtractModelFields(root, true).has_duplicate;
			no_alloc  = !ScopedCppAllocationTracker::AllocationDetected();
		} else {
			duplicate = ExtractModelFields(root, true).has_duplicate;
		}
		yyjson_doc_free(doc);
		return howdy::test::Expect(duplicate == expected_duplicate,
		                           label + ": duplicate mismatch") &&
		       howdy::test::Expect(no_alloc,
		                           label + ": unexpected C++ allocation via operator new");
	}

}  // namespace

#ifdef __GNUC__
#	pragma GCC diagnostic push
#	pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

auto operator new(std::size_t size) -> void * {
	CppAllocationTracker::RecordAllocation();
	void *ptr = std::malloc(size);
	if (ptr == nullptr) {
		throw std::bad_alloc();
	}
	return ptr;
}

auto operator delete(void *ptr) noexcept -> void {
	std::free(ptr);
}

auto operator delete(void *ptr, std::size_t size) noexcept -> void {
	(void)size;
	std::free(ptr);
}

auto operator new[](std::size_t size) -> void * {
	CppAllocationTracker::RecordAllocation();
	void *ptr = std::malloc(size);
	if (ptr == nullptr) {
		throw std::bad_alloc();
	}
	return ptr;
}

auto operator delete[](void *ptr) noexcept -> void {
	std::free(ptr);
}

auto operator delete[](void *ptr, std::size_t size) noexcept -> void {
	(void)size;
	std::free(ptr);
}

#ifdef __GNUC__
#	pragma GCC diagnostic pop
#endif

namespace howdy::test::user_model_codec {

	auto ExpectMetricParsing() -> bool {
		using howdy::native::FaceMetric;
		using howdy::native::UserModelStatus;

		bool       ok            = true;
		const auto expect_metric = [&](std::string_view spelling, FaceMetric expected) -> void {
			const auto metric_json = std::string("\"") + std::string(spelling) + "\"";
			const auto document    = howdy::native::user_model_codec::DecodeDocument(
			    ModelList({
			        ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
					          metric_json, R"("sface.onnx")"),
			    }),
			    kBackend, kModel);
			ok &= ExpectStatus(document.Result().status, UserModelStatus::kOk,
			                   std::string(spelling) + " stored metric is accepted");
			ok &= Expect(!document.Result().entries.empty() &&
			                 document.Result().entries.front().metric.has_value() &&
			                 *document.Result().entries.front().metric == expected,
			             std::string(spelling) + " stored metric parses to typed policy");
		};

		expect_metric("cosine", FaceMetric::kCosine);
		expect_metric("l2", FaceMetric::kL2);
		expect_metric("l2norm", FaceMetric::kL2Norm);
		expect_metric("L2NORM", FaceMetric::kL2Norm);

		const auto unknown = howdy::native::user_model_codec::DecodeDocument(
		    ModelList({
		        ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
				          R"("euclidean")", R"("sface.onnx")"),
		    }),
		    kBackend, kModel);
		ok &= ExpectStatus(unknown.Result().status, UserModelStatus::kParseError,
		                   "unknown stored metric is rejected");
		ok &= Expect(unknown.Result().error_message.contains("unknown face metric"),
		             "unknown stored metric reports explicit error");

		const auto legacy = howdy::native::user_model_codec::DecodeDocument(
		    ModelList({
		        ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
				          R"("L2NORM")", R"("sface.onnx")"),
		    }),
		    kBackend, kModel);
		const auto serialized = howdy::native::user_model_codec::SerializeDocument(legacy);
		ok &= Expect(serialized.has_value() && serialized->contains(R"("metric":"L2NORM")"),
		             "existing persisted metric spelling is preserved");

		const auto missing = howdy::native::user_model_codec::DecodeDocument(
		    R"([{"id":7,"time":1700000000,"label":"legacy","backend":"opencv_dnn_sface","model":"sface.onnx","data":[[1.0]]}])",
		    kBackend, kModel);
		ok &= ExpectStatus(missing.Result().status, UserModelStatus::kOk,
		                   "missing persisted metric remains compatible");
		ok &= Expect(!missing.Result().entries.empty() &&
		                 !missing.Result().entries.front().metric.has_value(),
		             "missing persisted metric remains absent");
		return ok;
	}

	auto ExpectStrictParserBehavior() -> bool {
		using howdy::native::UserModelStatus;

		bool ok = true;
		ok &= ExpectStatus(Decode("[").Result().status, UserModelStatus::kParseError,
		                   "malformed JSON returns kParseError");
		const auto malformed = Decode("[");
		ok &= Expect(malformed.Result().error_message == "Failed to parse user model JSON",
		             "parser failures use stable Howdy message");
		ok &= ExpectStatus(Decode("{}").Result().status, UserModelStatus::kInvalidShape,
		                   "non-array root returns kInvalidShape");
		ok &= ExpectStatus(Decode("[]").Result().status, UserModelStatus::kNoModel,
		                   "empty array returns kNoModel");

		const std::string bom("\xEF\xBB\xBF", 3);
		ok &= ExpectStatus(Decode(bom + ModelList({ModelJson()})).Result().status,
		                   UserModelStatus::kOk, "UTF-8 BOM is accepted");
		ok &= ExpectStatus(Decode("[/*comment*/" + ModelJson() + "]").Result().status,
		                   UserModelStatus::kParseError, "comments are rejected");
		ok &= ExpectStatus(Decode("[" + ModelJson() + ",]").Result().status,
		                   UserModelStatus::kParseError, "trailing comma is rejected");
		ok &= ExpectStatus(Decode(ModelList({ModelJson()}) + "[]").Result().status,
		                   UserModelStatus::kParseError, "second JSON document is rejected");
		ok &= ExpectStatus(Decode(ModelList({ModelJson()}) + "junk").Result().status,
		                   UserModelStatus::kParseError, "trailing junk is rejected");

		std::string invalid_utf8      = ModelList({ModelJson()});
		const auto  label_offset      = invalid_utf8.find("Office camera");
		invalid_utf8.at(label_offset) = static_cast<char>(0xFF);
		ok &= ExpectStatus(Decode(invalid_utf8).Result().status, UserModelStatus::kParseError,
		                   "invalid UTF-8 is rejected");
		for (const std::string_view number : {"NaN", "Infinity", "1e999"}) {
			ok &= ExpectStatus(
			    Decode(ModelList({
			               ModelJson("7", "1700000000", R"("Office camera")",
						             R"("opencv_dnn_sface")", R"("cosine")", R"("sface.onnx")",
						             "[[" + std::string(number) + "]]"),
			           }))
			        .Result()
			        .status,
			    UserModelStatus::kParseError, std::string(number) + " encoding is rejected");
		}
		return ok;
	}

	auto ExpectDuplicateKeyBehavior() -> bool {
		using howdy::native::UserModelStatus;

		bool ok = true;
		ok &= TestDuplicateDirectKey("{}", false, true, "empty object (no keys) has no duplicates");
		ok &= TestDuplicateDirectKey(R"({"id": 1})", false, true,
		                             "single known key has no duplicates");
		ok &= TestDuplicateDirectKey(R"({"future": 1})", false, true,
		                             "single unknown key has no duplicates");
		ok &= TestDuplicateDirectKey(
		    R"({"id": 7, "time": 1700000000, "label": "front", "backend": "opencv_dnn_sface"})",
		    false, true, "normal object with multiple distinct known keys has no duplicates");
		ok &= TestDuplicateDirectKey(R"({"id": 1, "id": 2})", true, true,
		                             "adjacent duplicate known key id is detected");
		ok &= TestDuplicateDirectKey(R"({"label": "a", "label": "b"})", true, true,
		                             "adjacent duplicate known key label is detected");
		ok &= TestDuplicateDirectKey(
		    R"({"id": 1, "time": 100, "label": "cam", "data": [[1.0]], "id": 2})", true, true,
		    "duplicate known key id appearing later is detected");
		ok &= TestDuplicateDirectKey(
		    R"({"id": 1, "time": 100, "label": "cam", "backend": "sface", "metric": "cosine", "model": "m", "time": 200})",
		    true, true, "duplicate known key time appearing later is detected");
		ok &= TestDuplicateDirectKey(R"({"id": 1, "future": 42})", false, true,
		                             "single unknown key alongside known key has no duplicates");
		ok &= TestDuplicateDirectKey(R"({"id": 1, "future_a": 1, "future_b": 2})", false, true,
		                             "multiple distinct unknown keys have no duplicates");
		ok &= TestDuplicateDirectKey(R"({"future": 1, "future": 2})", true, true,
		                             "adjacent duplicate unknown key is detected");
		ok &= TestDuplicateDirectKey(R"({"id": 1, "future": 1, "time": 100, "future": 2})", true,
		                             true, "duplicate unknown key appearing later is detected");
		ok &= TestDuplicateDirectKey(
		    R"({"id": 1, "time": 100, "label": "cam", "data": [], "backend": "opencv_dnn_sface", "metric": "cosine", "model": "sface.onnx"})",
		    false, true, "all seven known keys present exactly once have no duplicates");
		ok &= TestDuplicateDirectKey(
		    R"({"id": 1, "time": 100, "label": "cam", "data": [], "backend": "opencv_dnn_sface", "metric": "cosine", "model": "sface.onnx", "model": "sface2.onnx"})",
		    true, true, "all seven known keys with duplicate trailing key is detected");
		ok &= TestDuplicateDirectKey(
		    R"({"id": 1, "time": 100, "label": "cam", "data": [], "backend": "opencv_dnn_sface", "metric": "cosine", "model": "sface.onnx", "id": 2})",
		    true, true, "all seven known keys with duplicate leading key is detected");

		ok &= ExpectStatus(
		    Decode(
		        ModelList({
		            R"({"id":7,"time":1700000000,"label":"Office camera","backend":"opencv_dnn_sface","metric":"cosine","model":"sface.onnx","data":[[1.0]]})",
		        }))
		        .Result()
		        .status,
		    UserModelStatus::kOk, "all known keys decode strictly");
		ok &= ExpectStatus(
		    Decode(ModelList({
		               ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
					             R"("cosine")", R"("sface.onnx")", "[[1.0]]", ",\"id\":8"),
		           }))
		        .Result()
		        .status,
		    UserModelStatus::kInvalidShape, "duplicate known direct key is rejected in decode");
		ok &= ExpectStatus(
		    Decode(ModelList({
		               ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
					             R"("cosine")", R"("sface.onnx")", "[[1.0]]",
					             R"(,"future":1,"future":2)"),
		           }))
		        .Result()
		        .status,
		    UserModelStatus::kInvalidShape, "duplicate unknown direct key is rejected in decode");
		ok &= ExpectStatus(
		    Decode(ModelList({
		               ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
					             R"("cosine")", R"("sface.onnx")", "[[1.0]]",
					             R"(,"future_a":1,"future_b":2)"),
		           }))
		        .Result()
		        .status,
		    UserModelStatus::kOk, "multiple distinct unknown direct keys are accepted in decode");

		{
			std::string many_distinct = R"({"id":1)";
			for (int i = 0; i < 32; ++i) {
				many_distinct += ",\"extra_" + std::to_string(i) + "\":" + std::to_string(i);
			}
			const std::string many_dup = many_distinct + R"(,"extra_17":999})";
			many_distinct += '}';
			ok &= TestDuplicateDirectKey(many_distinct, false, false,
			                             "many distinct unknown keys have no duplicate");
			ok &= TestDuplicateDirectKey(many_dup, true, false,
			                             "duplicate among many unknown keys is detected");
		}
		const auto tolerant_duplicate =
		    Decode(ModelList({
		               ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
					             R"("cosine")", R"("sface.onnx")", "[[1.0]]", ",\"id\":8"),
		           }),
			       false);
		ok &= ExpectStatus(tolerant_duplicate.Result().status, UserModelStatus::kOk,
		                   "duplicate direct key is tolerated without strict shape");
		ok &= Expect(tolerant_duplicate.Result().entries.size() == 1,
		             "tolerant duplicate key preserves one entry");
		ok &= Expect(tolerant_duplicate.Result().entries.size() == 1 &&
		                 tolerant_duplicate.Result().entries.front().id == 8,
		             "tolerant duplicate key keeps the last ID");
		const auto tolerant_known_fields =
		    Decode(ModelList({
		               ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
					             R"("cosine")", R"("sface.onnx")", "[[1.0]]",
					             R"(,"label":"Backup camera","data":[[4.0,5.0]])"),
		           }),
			       false);
		ok &= ExpectStatus(tolerant_known_fields.Result().status, UserModelStatus::kOk,
		                   "duplicate label and data are tolerated without strict shape");
		ok &= Expect(tolerant_known_fields.Result().entries.size() == 1 &&
		                 tolerant_known_fields.Result().entries.front().label == "Backup camera",
		             "tolerant duplicate label keeps the last value");
		ok &= Expect(tolerant_known_fields.Result().entries.size() == 1 &&
		                 tolerant_known_fields.Result().entries.front().encodings ==
		                     std::vector<std::vector<float>>{{4.0F, 5.0F}},
		             "tolerant duplicate data keeps the last value");
		ok &= ExpectStatus(
		    Decode(ModelList({
		               ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
					             R"("cosine")", R"("sface.onnx")", "[[1.0]]",
					             R"(,"future":{"revision":1,"revision":2})"),
		           }))
		        .Result()
		        .status,
		    UserModelStatus::kOk, "nested unknown duplicate key is not recursively rejected");
		return ok;
	}

	auto ExpectMalformedScalarFields() -> bool {
		using howdy::native::UserModelStatus;

		bool ok = true;
		ok &= ExpectStatus(Decode(ModelList({ModelJson(R"("7")")})).Result().status,
		                   UserModelStatus::kInvalidShape, "string model id returns kInvalidShape");
		ok &= ExpectStatus(Decode(ModelList({ModelJson("7.0")})).Result().status,
		                   UserModelStatus::kInvalidShape, "real model id returns kInvalidShape");
		ok &= ExpectStatus(Decode(ModelList({ModelJson("2147483648")})).Result().status,
		                   UserModelStatus::kInvalidShape, "out-of-range model id is rejected");
		ok &=
		    ExpectStatus(Decode(ModelList({ModelJson("7", R"("bad")")})).Result().status,
			             UserModelStatus::kInvalidShape, "string model time returns kInvalidShape");
		ok &= ExpectStatus(Decode(ModelList({ModelJson("7", "1.5")})).Result().status,
		                   UserModelStatus::kInvalidShape, "real model time returns kInvalidShape");
		ok &= ExpectStatus(
		    Decode(ModelList({ModelJson("7", "18446744073709551615")})).Result().status,
		    UserModelStatus::kInvalidShape, "out-of-range model time is rejected");
		ok &= ExpectStatus(Decode(ModelList({ModelJson("7", "1700000000", "7")})).Result().status,
		                   UserModelStatus::kInvalidShape,
		                   "non-string model label returns kInvalidShape");
		ok &= ExpectStatus(
		    Decode(ModelList({ModelJson("7", "1700000000", R"("bad/name")")})).Result().status,
		    UserModelStatus::kParseError, "unsafe model label returns kParseError");
		return ok;
	}

	auto ExpectStrictShapeContract() -> bool {
		using howdy::native::UserModelStatus;

		bool              ok = true;
		const auto *const missing_data =
		    R"([{"id":7,"time":1700000000,"label":"Office camera","backend":"opencv_dnn_sface","metric":"cosine","model":"sface.onnx"}])";
		ok &=
		    ExpectStatus(Decode(missing_data, true).Result().status, UserModelStatus::kInvalidShape,
			             "missing data with strict shape returns kInvalidShape");
		const auto tolerant_missing_data = Decode(missing_data, false);
		ok &= ExpectStatus(tolerant_missing_data.Result().status, UserModelStatus::kOk,
		                   "missing data without strict shape returns kOk");
		ok &= Expect(tolerant_missing_data.Result().entries.size() == 1 &&
		                 tolerant_missing_data.Result().entries.front().encodings.empty(),
		             "missing data without strict shape preserves entry with zero encodings");

		const auto non_array_encoding = ModelList({
		    ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
			          R"("cosine")", R"("sface.onnx")", R"([[1.0],"bad",[2.0]])"),
		});
		const auto tolerant_non_array = Decode(non_array_encoding, false);
		ok &= ExpectStatus(tolerant_non_array.Result().status, UserModelStatus::kOk,
		                   "non-array encoding without strict shape returns kOk");
		ok &= Expect(tolerant_non_array.Result().entries.size() == 1 &&
		                 tolerant_non_array.Result().entries.front().encodings.size() == 2,
		             "non-array encoding without strict shape is skipped");
		ok &= ExpectStatus(Decode(non_array_encoding, true).Result().status,
		                   UserModelStatus::kInvalidShape,
		                   "non-array encoding with strict shape returns kInvalidShape");

		const auto *const legacy_missing_id =
		    R"([{"label":"legacy","backend":"opencv_dnn_sface","data":[[1.0]]}])";
		const auto tolerant_missing_id = Decode(legacy_missing_id, false);
		ok &= ExpectStatus(tolerant_missing_id.Result().status, UserModelStatus::kOk,
		                   "missing ID without strict shape returns kOk");
		ok &= Expect(tolerant_missing_id.Result().entries.front().id == -1,
		             "missing ID without strict shape preserves legacy sentinel");
		return ok;
	}

	auto ExpectEncodingValidation() -> bool {
		using howdy::native::UserModelStatus;
		using howdy::native::user_model_limits::kMaxEncodingLength;

		bool ok = true;
		ok &= ExpectStatus(howdy::native::user_model_codec::ValidateEncoding({}).status,
		                   UserModelStatus::kOversized, "empty encoding returns kOversized");
		ok &= ExpectStatus(
		    howdy::native::user_model_codec::ValidateEncoding(std::array{0.0F, 1.0F, -2.5F}).status,
		    UserModelStatus::kOk, "finite valid encoding returns kOk");
		ok &= ExpectStatus(howdy::native::user_model_codec::ValidateEncoding(
		                       std::array{std::numeric_limits<float>::quiet_NaN()})
		                       .status,
		                   UserModelStatus::kInvalidShape, "NaN encoding returns kInvalidShape");
		ok &=
		    ExpectStatus(howdy::native::user_model_codec::ValidateEncoding(
		                     std::array{std::numeric_limits<float>::infinity()})
			                 .status,
			             UserModelStatus::kInvalidShape, "infinity encoding returns kInvalidShape");
		ok &= ExpectStatus(howdy::native::user_model_codec::ValidateEncoding(
		                       std::vector<float>(kMaxEncodingLength + 1, 0.0F))
		                       .status,
		                   UserModelStatus::kOversized,
		                   "oversized encoding length returns kOversized");
		return ok;
	}

	auto ExpectAdditionalShapeEdges() -> bool {
		using howdy::native::UserModelStatus;

		bool              ok = true;
		const auto *const missing_id =
		    R"([{"time":1700000000,"label":"Office camera","backend":"opencv_dnn_sface","metric":"cosine","model":"sface.onnx","data":[[1.0]]}])";
		ok &= ExpectStatus(Decode(missing_id).Result().status, UserModelStatus::kInvalidShape,
		                   "missing strict model ID returns kInvalidShape");
		ok &=
		    ExpectStatus(Decode(ModelList({ModelJson("-1")})).Result().status,
			             UserModelStatus::kInvalidShape, "negative model ID returns kInvalidShape");

		const auto signed_time = Decode(ModelList({ModelJson("7", "-1")}));
		ok &= ExpectStatus(signed_time.Result().status, UserModelStatus::kOk,
		                   "negative model timestamp returns kOk");
		ok &= Expect(!signed_time.Result().entries.empty() &&
		                 signed_time.Result().entries.front().time == -1,
		             "negative model timestamp is preserved");

		const std::vector<std::string> invalid_metadata = {
		    ModelJson("7", "1700000000", R"("Office camera")", "7"),
		    ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")", "7"),
		    ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
			          R"("cosine")", "7"),
		};
		for (const auto &content : invalid_metadata) {
			ok &= ExpectStatus(Decode(ModelList({content})).Result().status,
			                   UserModelStatus::kInvalidShape,
			                   "non-string model metadata returns kInvalidShape");
		}

		const auto tolerant_label = Decode(ModelList({ModelJson("7", "1700000000", "7")}), false);
		ok &= ExpectStatus(tolerant_label.Result().status, UserModelStatus::kOk,
		                   "tolerant non-string label returns kOk");
		ok &= Expect(!tolerant_label.Result().entries.empty() &&
		                 tolerant_label.Result().entries.front().label.empty(),
		             "tolerant non-string label becomes empty");

		ok &= ExpectStatus(
		    Decode(ModelList({
		               ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
					             R"("cosine")", R"("sface.onnx")", R"("not-an-array")"),
		           }))
		        .Result()
		        .status,
		    UserModelStatus::kInvalidShape, "non-array model data returns kInvalidShape");
		ok &= ExpectStatus(Decode("[7]").Result().status, UserModelStatus::kInvalidShape,
		                   "non-object model entry returns kInvalidShape");
		for (const std::string_view value : {"null", "\"not-a-number\"", "{}"}) {
			ok &= ExpectStatus(
			    Decode(ModelList({
			               ModelJson("7", "1700000000", R"("Office camera")",
						             R"("opencv_dnn_sface")", R"("cosine")", R"("sface.onnx")",
						             "[[" + std::string(value) + "]]"),
			           }))
			        .Result()
			        .status,
			    UserModelStatus::kInvalidShape,
			    std::string(value) + " encoding element returns kInvalidShape");
		}
		ok &= ExpectStatus(
		    Decode(ModelList({
		               ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
					             R"("cosine")", R"("sface.onnx")", "[[]]"),
		           }))
		        .Result()
		        .status,
		    UserModelStatus::kOversized, "empty stored encoding returns kOversized");

		for (const std::string_view number : {"1e39", "-1e39"}) {
			const auto encoding = "[[" + std::string(number) + "]]";
			const auto document = Decode(ModelList({
			    ModelJson("7", "1700000000", R"("Office camera")", R"("opencv_dnn_sface")",
				          R"("cosine")", R"("sface.onnx")", encoding),
			}));
			ok &= ExpectStatus(document.Result().status, UserModelStatus::kInvalidShape,
			                   std::string(number) +
			                       " encoding outside float range returns kInvalidShape");
		}

		const auto tolerant_max_id = Decode(ModelList({ModelJson("2147483647")}), false);
		ok &= ExpectStatus(tolerant_max_id.Result().status, UserModelStatus::kOk,
		                   "tolerant INT_MAX model ID returns kOk");
		ok &= Expect(tolerant_max_id.Result().next_id == std::numeric_limits<int>::max(),
		             "tolerant INT_MAX model ID preserves allocation boundary");
		return ok;
	}

}  // namespace howdy::test::user_model_codec
