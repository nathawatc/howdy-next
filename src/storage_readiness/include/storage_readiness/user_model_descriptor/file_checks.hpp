#pragma once

#include "base/absolute_path.hpp"
#include "base/user_names.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "support/file_metadata.hpp"
#include "support/scoped_fd.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include <sys/types.h>

namespace howdy::native::user_model_store_internal {

	// Fail closed: a result that names no status is a failure, never a missing model.
	struct UserModelReadinessResult {
		UserModelStatus             status = UserModelStatus::kParseError;
		std::string                 error_message;
		std::optional<AbsolutePath> path;
	};

	// Fail closed: a result that names no status never passes as a validated descriptor.
	struct ModelFdError {
		UserModelStatus status = UserModelStatus::kParseError;
		std::string     error_message;
	};

	[[nodiscard]] auto WithErrno(std::string message, int error_number) -> std::string;

	[[nodiscard]] auto OpenErrorMeansNotRegularFile(int error_number) -> bool;

	[[nodiscard]] auto NotRegularFileMessage(std::string_view             label,
	                                         const std::filesystem::path &display_path)
	    -> std::string;

	[[nodiscard]] auto UserModelInspectionFailedMessage(const std::filesystem::path &display_path,
	                                                    int error_number) -> std::string;

	[[nodiscard]] auto SnapshotFromMetadata(const FileMetadata &metadata) -> UserModelFileSnapshot;

	enum class EmptyModelPolicy : std::uint8_t {
		kReject,
		// For writers and inspection, so clear can still remove a damaged empty model.
		kAccept,
	};

	// The one check of an opened model file, for every reader, writer and inspection: a regular
	// file owned by `owner_uid`, not group- or world-writable, with one link, and not empty unless
	// `empty_policy` accepts that.
	[[nodiscard]] auto ValidateOpenedModelFd(const ScopedFd              &file,
	                                         const std::filesystem::path &display_path,
	                                         uid_t owner_uid, EmptyModelPolicy empty_policy)
	    -> std::expected<FileMetadata, ModelFdError>;

	// The read-only path walk: validates user, directory tree, and model file. Never creates
	// anything.
	[[nodiscard]] auto CheckReadiness(const UserModelLocation &config, const ModelUserName &user)
	    -> UserModelReadinessResult;

}  // namespace howdy::native::user_model_store_internal
