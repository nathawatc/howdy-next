#pragma once

#include "base/face_metric.hpp"
#include "storage_readiness/user_model_status.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace howdy::native {

	struct UserModelEntry {
		int                             id   = -1;
		std::int64_t                    time = 0;
		std::string                     label;
		std::string                     backend;
		std::optional<FaceMetric>       metric;
		std::string                     model;
		std::vector<std::vector<float>> encodings;
	};

	struct NewUserModelEntry {
		std::string                     label;
		std::string                     backend;
		FaceMetric                      metric = FaceMetric::kCosine;
		std::string                     model;
		std::vector<std::vector<float>> encodings;
	};

	struct UserModelListResult {
		UserModelStatus             status = UserModelStatus::kNoModel;
		std::string                 error_message;
		std::vector<UserModelEntry> entries;
		int                         next_id = 0;
	};

	struct UserModelFileSnapshot {
		std::uint64_t  dev            = 0;
		std::uint64_t  inode          = 0;
		std::uintmax_t size           = 0;
		std::int64_t   mtime_seconds  = 0;
		std::int64_t   mtime_nanosecs = 0;
		std::int64_t   ctime_seconds  = 0;
		std::int64_t   ctime_nanosecs = 0;

		friend auto operator==(const UserModelFileSnapshot &, const UserModelFileSnapshot &)
		    -> bool = default;
	};

	struct UserModelInspectResult {
		UserModelStatus                      status = UserModelStatus::kNoModel;
		std::string                          error_message;
		std::optional<UserModelFileSnapshot> snapshot;
	};

	struct UserModelEntryExpectation {
		int                       id   = -1;
		std::int64_t              time = 0;
		std::string               label;
		std::string               backend;
		std::optional<FaceMetric> metric;
		std::string               model;
	};

	struct UserModelMutationResult {
		UserModelStatus status = UserModelStatus::kOk;
		std::string     error_message;
		UserModelEntry  entry;
		bool            removed_last = false;
	};

	struct EncodingModelInfo {
		int         id = -1;
		std::string label;
	};

	struct StoredEncodings {
		std::vector<std::vector<float>> encodings;
		std::vector<EncodingModelInfo>  models;
	};

	struct UserModelLoadResult {
		UserModelStatus status = UserModelStatus::kNoModel;
		std::string     error_message;
		StoredEncodings stored;
	};

}  // namespace howdy::native
