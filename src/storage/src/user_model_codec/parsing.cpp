#include "base/face_metric.hpp"
#include "internal.hpp"
#include "storage_readiness/user_model_label.hpp"
#include "storage_readiness/user_model_limits.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <yyjson.h>

namespace howdy::native::user_model_codec_internal {

	namespace {

		constexpr auto kStoredModelsIncompatibleMessage =
		    "Stored face models use incompatible face-recognition metadata";

		auto JsonDepthWithinLimit(yyjson_val *root) -> bool {
			std::vector<std::pair<yyjson_val *, std::size_t>> pending{{root, 1}};
			while (!pending.empty()) {
				const auto [value, depth] = pending.back();
				pending.pop_back();
				const bool is_container = yyjson_is_arr(value) || yyjson_is_obj(value);
				if (is_container && depth > user_model_limits::kMaxJsonNestingDepth) {
					return false;
				}
				const auto child_depth = [depth](yyjson_val *child) -> std::size_t {
					return depth +
					       static_cast<std::size_t>(yyjson_is_arr(child) || yyjson_is_obj(child));
				};

				if (yyjson_is_arr(value)) {
					size_t      index = 0;
					size_t      count = 0;
					yyjson_val *child = nullptr;
					yyjson_arr_foreach(value, index, count, child) {
						pending.emplace_back(child, child_depth(child));
					}
				} else if (yyjson_is_obj(value)) {
					auto iterator = yyjson_obj_iter_with(value);
					while (auto *key = yyjson_obj_iter_next(&iterator)) {
						auto *child = yyjson_obj_iter_get_val(key);
						pending.emplace_back(child, child_depth(child));
					}
				}
			}
			return true;
		}

		auto ValidateCompatibility(const UserModelEntry &entry, const std::string &expected_backend,
		                           const std::string &expected_model) -> UserModelListResult {
			if (!expected_backend.empty() && !entry.backend.empty() &&
			    entry.backend != expected_backend) {
				return UserModelListFailure(UserModelStatus::kIncompatibleBackend,
				                            kStoredModelsIncompatibleMessage);
			}
			if (!expected_model.empty() && !entry.model.empty() && entry.model != expected_model) {
				return UserModelListFailure(UserModelStatus::kIncompatibleModel,
				                            kStoredModelsIncompatibleMessage);
			}
			return UserModelListResult{.status = UserModelStatus::kOk};
		}

		enum class ModelKeyBit : std::uint8_t {
			kNone    = 0,
			kId      = 1U << 0U,
			kTime    = 1U << 1U,
			kLabel   = 1U << 2U,
			kData    = 1U << 3U,
			kBackend = 1U << 4U,
			kMetric  = 1U << 5U,
			kModel   = 1U << 6U,
		};

		constexpr auto ClassifyModelKey(std::string_view name) noexcept -> ModelKeyBit {
			if (name == kModelIdField) {
				return ModelKeyBit::kId;
			}
			if (name == kModelTimeField) {
				return ModelKeyBit::kTime;
			}
			if (name == kModelLabelField) {
				return ModelKeyBit::kLabel;
			}
			if (name == kModelDataField) {
				return ModelKeyBit::kData;
			}
			if (name == kModelBackendField) {
				return ModelKeyBit::kBackend;
			}
			if (name == kModelMetricField) {
				return ModelKeyBit::kMetric;
			}
			if (name == kModelNameField) {
				return ModelKeyBit::kModel;
			}
			return ModelKeyBit::kNone;
		}

		class UnknownKeySet {
		public:
			void Add(std::string_view key) {
				if (overflowed_) {
					overflow_.push_back(key);
					return;
				}
				if (inline_count_ < inline_.size()) {
					inline_.at(inline_count_++) = key;
					return;
				}
				overflow_.reserve(inline_.size() + 1);
				overflow_.assign(inline_.begin(), inline_.end());
				overflow_.push_back(key);
				overflowed_ = true;
			}

			[[nodiscard]] auto HasDuplicate() -> bool {
				if (overflowed_) {
					std::ranges::sort(overflow_);
					return std::ranges::adjacent_find(overflow_) != overflow_.end();
				}
				if (inline_count_ <= 1) {
					return false;
				}
				const auto keys = std::span(inline_.data(), inline_count_);
				std::ranges::sort(keys);
				return std::ranges::adjacent_find(keys) != keys.end();
			}

		private:
			static constexpr std::size_t kInlineCapacity = 8;

			std::array<std::string_view, kInlineCapacity> inline_{};
			std::size_t                                   inline_count_ = 0;
			std::vector<std::string_view>                 overflow_;
			bool                                          overflowed_ = false;
		};

	}  // namespace

	auto ExtractModelFields(yyjson_val *model_obj, bool check_duplicates) -> ExtractedModelFields {
		ExtractedModelFields fields;
		std::uint8_t         seen_known_keys = 0;
		UnknownKeySet        unknown_keys;
		auto                 iterator = yyjson_obj_iter_with(model_obj);
		while (yyjson_val *const key = yyjson_obj_iter_next(&iterator)) {
			const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
			ReadOnlyVal *const     val       = yyjson_obj_iter_get_val(key);
			const auto             known     = ClassifyModelKey(name);
			const auto             known_bit = std::to_underlying(known);
			if (known_bit != 0) {
				if (check_duplicates && (seen_known_keys & known_bit) != 0) {
					fields.has_duplicate = true;
					return fields;
				}
				seen_known_keys |= known_bit;
				switch (known) {
					case ModelKeyBit::kId:
						fields.id = val;
						break;
					case ModelKeyBit::kTime:
						fields.time = val;
						break;
					case ModelKeyBit::kLabel:
						fields.label = val;
						break;
					case ModelKeyBit::kData:
						fields.data = val;
						break;
					case ModelKeyBit::kBackend:
						fields.backend = val;
						break;
					case ModelKeyBit::kMetric:
						fields.metric = val;
						break;
					case ModelKeyBit::kModel:
						fields.model = val;
						break;
					case ModelKeyBit::kNone:
						break;
				}
			} else if (check_duplicates) {
				unknown_keys.Add(name);
			}
		}
		if (check_duplicates && unknown_keys.HasDuplicate()) {
			fields.has_duplicate = true;
		}
		return fields;
	}

	namespace {

		auto ReadIntField(ReadOnlyVal *value, bool strict_shape) -> std::optional<int> {
			if (value == nullptr) {
				return strict_shape ? std::nullopt : std::optional<int>(-1);
			}
			if (!yyjson_is_int(value)) {
				return std::nullopt;
			}
			if (yyjson_is_uint(value)) {
				const auto raw = yyjson_get_uint(value);
				return std::in_range<int>(raw) ? std::optional<int>(static_cast<int>(raw))
				                               : std::nullopt;
			}
			const auto raw = yyjson_get_sint(value);
			return std::in_range<int>(raw) ? std::optional<int>(static_cast<int>(raw))
			                               : std::nullopt;
		}

		auto ReadTimeField(ReadOnlyVal *value) -> std::optional<std::int64_t> {
			if (value == nullptr) {
				return 0;
			}
			if (!yyjson_is_int(value)) {
				return std::nullopt;
			}
			if (yyjson_is_uint(value)) {
				const auto raw = yyjson_get_uint(value);
				return std::in_range<std::int64_t>(raw)
				           ? std::optional<std::int64_t>(static_cast<std::int64_t>(raw))
						   : std::nullopt;
			}
			return static_cast<std::int64_t>(yyjson_get_sint(value));
		}

		auto ReadStringField(ReadOnlyVal *value, bool strict_shape) -> std::optional<std::string> {
			if (value == nullptr) {
				return std::string();
			}
			if (!yyjson_is_str(value)) {
				return strict_shape ? std::nullopt : std::optional<std::string>(std::string());
			}
			return std::string(yyjson_get_str(value), yyjson_get_len(value));
		}

		struct EncodingParseResult {
			UserModelListResult result{.status = UserModelStatus::kOk};
			std::vector<float>  encoding;
		};

		auto ParseEncoding(yyjson_val *encoding_json) -> EncodingParseResult {
			if (!yyjson_is_arr(encoding_json)) {
				return EncodingParseResult{
				    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
					                               "Stored face encoding is not an array"),
				};
			}
			const auto encoding_size = yyjson_arr_size(encoding_json);
			if (encoding_size == 0 || encoding_size > user_model_limits::kMaxEncodingLength) {
				return EncodingParseResult{
				    .result = UserModelListFailure(UserModelStatus::kOversized,
					                               std::string(kStoredEncodingLimitMessage)),
				};
			}

			std::vector<float> encoding;
			encoding.reserve(encoding_size);
			size_t       index = 0;
			size_t       count = 0;
			ReadOnlyVal *value = nullptr;
			yyjson_arr_foreach(encoding_json, index, count, value) {
				if (!yyjson_is_num(value)) {
					return EncodingParseResult{
					    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
						                               std::string(kStoredEncodingInvalidMessage)),
					};
				}
				const auto number = yyjson_get_num(value);
				if (!std::isfinite(number) || number < -std::numeric_limits<float>::max() ||
				    number > std::numeric_limits<float>::max()) {
					return EncodingParseResult{
					    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
						                               std::string(kStoredEncodingInvalidMessage)),
					};
				}
				encoding.push_back(static_cast<float>(number));
			}

			return EncodingParseResult{.encoding = std::move(encoding)};
		}

		struct EntryParseResult {
			UserModelListResult result{.status = UserModelStatus::kOk};
			UserModelEntry      entry;
		};

		struct MetadataParseResult {
			UserModelListResult       result{.status = UserModelStatus::kOk};
			std::string               backend;
			std::optional<FaceMetric> metric;
			std::string               model;
		};

		auto ParseMetadata(const ExtractedModelFields &fields, bool strict_shape)
		    -> MetadataParseResult {
			const auto backend     = ReadStringField(fields.backend, strict_shape);
			const auto metric_text = ReadStringField(fields.metric, strict_shape);
			const auto model_name  = ReadStringField(fields.model, strict_shape);
			if (!backend.has_value() || !metric_text.has_value() || !model_name.has_value()) {
				return MetadataParseResult{
				    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
					                               "Stored face model metadata is invalid"),
				};
			}
			const std::optional<FaceMetric> metric =
			    metric_text->empty() ? std::optional<FaceMetric>{} : ParseFaceMetric(*metric_text);
			if (!metric_text->empty() && !metric.has_value()) {
				return MetadataParseResult{
				    .result =
				        UserModelListFailure(UserModelStatus::kParseError,
						                     "Stored face model contains an unknown face metric"),
				};
			}
			return MetadataParseResult{.backend = *backend, .metric = metric, .model = *model_name};
		}

		auto ParseModelEntry(yyjson_val *model, const std::string &expected_backend,
		                     const std::string &expected_model, bool strict_shape)
		    -> EntryParseResult {
			if (!yyjson_is_obj(model)) {
				return EntryParseResult{
				    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
					                               "Model file contains an invalid model entry"),
				};
			}
			const auto fields = ExtractModelFields(model, strict_shape);
			if (fields.has_duplicate) {
				return EntryParseResult{
				    .result =
				        UserModelListFailure(UserModelStatus::kInvalidShape,
						                     "Stored face model entry contains duplicate keys"),
				};
			}

			const auto id = ReadIntField(fields.id, strict_shape);
			if (!id.has_value()) {
				return EntryParseResult{
				    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
					                               "Stored face model ID is not an integer"),
				};
			}
			if (strict_shape && *id < 0) {
				return EntryParseResult{
				    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
					                               "Stored face model ID must not be negative"),
				};
			}

			const auto time = ReadTimeField(fields.time);
			if (!time.has_value()) {
				return EntryParseResult{
				    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
					                               "Stored face model timestamp is not an integer"),
				};
			}

			const auto label = ReadStringField(fields.label, strict_shape);
			if (!label.has_value()) {
				return EntryParseResult{
				    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
					                               "Stored face model label is not a string"),
				};
			}
			auto metadata = ParseMetadata(fields, strict_shape);
			if (metadata.result.status != UserModelStatus::kOk) {
				return EntryParseResult{.result = std::move(metadata.result)};
			}

			UserModelEntry entry{
			    .id      = *id,
			    .time    = *time,
			    .label   = *label,
			    .backend = std::move(metadata.backend),
			    .metric  = metadata.metric,
			    .model   = std::move(metadata.model),
			};
			if (!IsValidModelLabel(entry.label)) {
				return EntryParseResult{
				    .result = UserModelListFailure(UserModelStatus::kParseError,
					                               "Model label contains unsafe path characters"),
				};
			}
			if (const auto compatibility =
			        ValidateCompatibility(entry, expected_backend, expected_model);
			    compatibility.status != UserModelStatus::kOk) {
				return EntryParseResult{.result = compatibility};
			}

			ReadOnlyVal *data = fields.data;
			if (!yyjson_is_arr(data)) {
				if (strict_shape) {
					return EntryParseResult{
					    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
						                               "Stored face model data is not an array"),
					};
				}
				return EntryParseResult{.entry = std::move(entry)};
			}
			if (yyjson_arr_size(data) > user_model_limits::kMaxEncodingsPerModel) {
				return EntryParseResult{
				    .result = UserModelListFailure(UserModelStatus::kOversized,
					                               std::string(kStoredEncodingsLimitMessage)),
				};
			}

			entry.encodings.reserve(yyjson_arr_size(data));
			size_t      index         = 0;
			size_t      count         = 0;
			yyjson_val *encoding_json = nullptr;
			yyjson_arr_foreach(data, index, count, encoding_json) {
				if (!yyjson_is_arr(encoding_json)) {
					if (strict_shape) {
						return EntryParseResult{
						    .result = UserModelListFailure(UserModelStatus::kInvalidShape,
							                               "Stored face encoding is not an array"),
						};
					}
					continue;
				}
				auto encoding = ParseEncoding(encoding_json);
				if (encoding.result.status != UserModelStatus::kOk) {
					return EntryParseResult{.result = std::move(encoding.result)};
				}
				entry.encodings.push_back(std::move(encoding.encoding));
			}

			return EntryParseResult{.entry = std::move(entry)};
		}

		auto ParseEntries(yyjson_val *models, const std::string &expected_backend,
		                  const std::string &expected_model, bool strict_shape)
		    -> UserModelListResult {
			if (!yyjson_is_arr(models)) {
				return UserModelListFailure(UserModelStatus::kInvalidShape,
				                            "Model file is not a valid model list");
			}
			const auto model_count = yyjson_arr_size(models);
			if (model_count == 0) {
				return UserModelListResult{.status = UserModelStatus::kNoModel};
			}
			if (model_count > user_model_limits::kMaxStoredModels) {
				return UserModelListFailure(UserModelStatus::kOversized,
				                            std::string(kStoredModelListLimitMessage));
			}

			UserModelListResult result{.status = UserModelStatus::kOk};
			std::set<int>       seen_ids;
			size_t              index = 0;
			size_t              count = 0;
			yyjson_val         *model = nullptr;
			yyjson_arr_foreach(models, index, count, model) {
				auto parsed =
				    ParseModelEntry(model, expected_backend, expected_model, strict_shape);
				if (parsed.result.status != UserModelStatus::kOk) {
					return parsed.result;
				}
				auto const &entry = parsed.entry;
				if (strict_shape && !seen_ids.insert(entry.id).second) {
					return UserModelListFailure(UserModelStatus::kInvalidShape,
					                            "Stored face model IDs must be unique");
				}
				if (entry.id == std::numeric_limits<int>::max()) {
					if (strict_shape) {
						return UserModelListFailure(UserModelStatus::kInvalidShape,
						                            std::string(kStoredModelIdLimitMessage));
					}
					result.next_id = std::numeric_limits<int>::max();
				} else {
					result.next_id = std::max(result.next_id, entry.id + 1);
				}
				result.entries.push_back(std::move(parsed.entry));
			}
			return result;
		}

	}  // namespace

	auto DecodeDocumentJson(std::string_view input, const std::string &expected_backend,
	                        const std::string &expected_model, bool strict_shape)
	    -> DecodedDocumentJson {
		user_model_codec_internal::YyjsonDocPtr parsed_owner(
		    yyjson_read(input.data(), input.size(), YYJSON_READ_ALLOW_BOM));
		if (!parsed_owner) {
			return DecodedDocumentJson{
			    .result = UserModelListFailure(UserModelStatus::kParseError,
				                               "Failed to parse user model JSON"),
			};
		}

		try {
			if (!JsonDepthWithinLimit(yyjson_doc_get_root(parsed_owner.get()))) {
				return DecodedDocumentJson{
				    .result = UserModelListFailure(UserModelStatus::kOversized,
					                               "User model JSON nesting exceeds safety limit"),
				};
			}
			auto result = ParseEntries(yyjson_doc_get_root(parsed_owner.get()), expected_backend,
			                           expected_model, strict_shape);
			return DecodedDocumentJson{
			    .result = std::move(result),
			    .doc    = std::move(parsed_owner),
			};
		} catch (const std::bad_alloc &) {
			return DecodedDocumentJson{
			    .result = UserModelListFailure(UserModelStatus::kParseError,
				                               "Failed to process user model JSON"),
			};
		}
	}

}  // namespace howdy::native::user_model_codec_internal
