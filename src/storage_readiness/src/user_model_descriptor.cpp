#include "storage_readiness/user_model_descriptor.hpp"

#include "base/absolute_path.hpp"
#include "base/error_message.hpp"
#include "base/user_names.hpp"
#include "storage_readiness/user_model_descriptor/file_checks.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/user_model_path.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "storage_readiness/verified_model_fd.hpp"
#include "support/file_metadata.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <cerrno>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <sys/types.h>

namespace howdy::native::user_model_store_internal {

	namespace {

		auto ReadinessFailure(UserModelStatus status, std::string message,
		                      std::optional<AbsolutePath> path = {}) -> UserModelReadinessResult {
			return UserModelReadinessResult{
			    .status        = status,
			    .error_message = std::move(message),
			    .path          = std::move(path),
			};
		}

	}  // namespace

	auto WithErrno(std::string message, int error_number) -> std::string {
		return std::move(message) + " (" + SystemErrorMessage(error_number) + ")";
	}

	// O_NOFOLLOW fails a symlink with ELOOP, a directory cannot be opened for writing, and a
	// socket cannot be opened at all (ENXIO).
	auto OpenErrorMeansNotRegularFile(int error_number) -> bool {
		return error_number == ELOOP || error_number == EISDIR || error_number == ENXIO;
	}

	auto NotRegularFileMessage(std::string_view label, const std::filesystem::path &path)
	    -> std::string {
		return std::string(label) + " must be a regular file: " + path.string();
	}

	auto UserModelInspectionFailedMessage(const std::filesystem::path &path, int error_number)
	    -> std::string {
		return WithErrno(std::string(kUserModelFileInspectionFailedMessage) + ": " + path.string(),
		                 error_number);
	}

	auto SnapshotFromMetadata(const FileMetadata &metadata) -> UserModelFileSnapshot {
		return UserModelFileSnapshot{
		    .dev            = metadata.Device(),
		    .inode          = metadata.Inode(),
		    .size           = static_cast<std::uintmax_t>(metadata.Size()),
		    .mtime_seconds  = metadata.Modified().seconds,
		    .mtime_nanosecs = metadata.Modified().nanoseconds,
		    .ctime_seconds  = metadata.Changed().seconds,
		    .ctime_nanosecs = metadata.Changed().nanoseconds,
		};
	}

	auto ValidateOpenedModelFd(const ScopedFd &file, const std::filesystem::path &display_path,
	                           uid_t owner_uid, EmptyModelPolicy empty_policy)
	    -> std::expected<FileMetadata, ModelFdError> {
		auto opened = InspectOpenFile(file);
		if (!opened) {
			return std::unexpected(ModelFdError{
			    .status        = UserModelStatus::kParseError,
			    .error_message = UserModelInspectionFailedMessage(display_path, opened.error()),
			});
		}
		const auto security =
		    opened->CheckRegularFile(display_path, kUserModelFileLabel, owner_uid);
		if (!security.ok) {
			return std::unexpected(ModelFdError{
			    .status        = UserModelStatus::kInsecurePath,
			    .error_message = security.error_message,
			});
		}
		// No writer leaves an empty model: a first model is linked in whole at commit, and
		// commits never truncate. An empty file is damaged storage, such as a placeholder an
		// older version left behind, and is reported by name rather than as unparsable JSON.
		if (opened->Size() == 0 && empty_policy == EmptyModelPolicy::kReject) {
			return std::unexpected(ModelFdError{
			    .status        = UserModelStatus::kParseError,
			    .error_message = std::string(kUserModelFileEmptyMessage) + display_path.string(),
			});
		}
		return *opened;
	}

	namespace {

		auto CheckNamedModel(const AbsolutePath &models_dir, const ModelUserName &user,
		                     uid_t                                         owner_uid,
		                     const file_security_internal::ValidationRoot &validation_root)
		    -> UserModelReadinessResult {
			const auto model_path = ResolveUserModelPath(models_dir, user);
			if (!model_path) {
				return ReadinessFailure(UserModelStatus::kInvalidUser, kInvalidUserNameMessage);
			}

			const auto directory_security = CheckSecureRootOwnedDirectoryTree(
			    models_dir.Path(), kUserModelsDirectoryLabel, owner_uid, validation_root);
			if (!directory_security.ok) {
				if (directory_security.error_code == ENOENT) {
					return ReadinessFailure(UserModelStatus::kNoModelDirectory, {}, model_path);
				}
				if (directory_security.error_code != 0) {
					return ReadinessFailure(UserModelStatus::kParseError,
					                        directory_security.error_message, model_path);
				}
				return ReadinessFailure(UserModelStatus::kInsecurePath,
				                        directory_security.error_message, model_path);
			}

			const auto file_security =
			    CheckSecureRootOwnedFile(model_path->Path(), kUserModelFileLabel, owner_uid);
			if (!file_security.ok) {
				if (file_security.error_code == ENOENT) {
					return ReadinessFailure(UserModelStatus::kNoModel, {}, model_path);
				}
				if (file_security.error_code != 0) {
					return ReadinessFailure(UserModelStatus::kParseError,
					                        file_security.error_message, model_path);
				}
				return ReadinessFailure(UserModelStatus::kInsecurePath, file_security.error_message,
				                        model_path);
			}

			return UserModelReadinessResult{
			    .status = UserModelStatus::kOk,
			    .path   = model_path,
			};
		}

		struct OpenedModel {
			ScopedFd     fd;
			AbsolutePath path;
		};

		auto DescriptorFailure(UserModelDescriptorStatus status, std::string message = {})
		    -> std::unexpected<UserModelDescriptorError> {
			return std::unexpected(UserModelDescriptorError{
			    .status        = status,
			    .error_message = std::move(message),
			});
		}

		auto OpenReadyModel(UserModelReadinessResult readiness)
		    -> std::expected<OpenedModel, UserModelDescriptorError> {
			const auto outcome = Classify(readiness.status);
			if (outcome == UserModelOutcome::kAbsent) {
				return DescriptorFailure(UserModelDescriptorStatus::kMissing);
			}
			if (readiness.status == UserModelStatus::kInvalidUser) {
				return DescriptorFailure(UserModelDescriptorStatus::kInvalidUser,
				                         kInvalidUserNameMessage);
			}
			if (outcome != UserModelOutcome::kOk) {
				return DescriptorFailure(UserModelDescriptorStatus::kInvalidStorage,
				                         readiness.error_message.empty()
				                             ? "Failed to validate user model file"
											 : std::move(readiness.error_message));
			}

			auto &path = readiness.path;
			if (!path) {
				return DescriptorFailure(UserModelDescriptorStatus::kInvalidStorage,
				                         "Invalid model path");
			}
			auto model = OpenReadOnlyNoFollow(*path);
			if (!model) {
				const int error_number = model.error();
				if (error_number == ENOENT) {
					return DescriptorFailure(UserModelDescriptorStatus::kMissing);
				}
				return DescriptorFailure(
				    UserModelDescriptorStatus::kInvalidStorage,
				    WithErrno("Failed to open user model file: " + path->Path().string(),
					          error_number));
			}
			return OpenedModel{.fd = std::move(*model), .path = std::move(*path)};
		}

	}  // namespace

	auto CheckReadiness(const UserModelLocation &config, const ModelUserName &user)
	    -> UserModelReadinessResult {
		return CheckNamedModel(config.models_dir, user, config.owner_uid, config.validation_root);
	}

}  // namespace howdy::native::user_model_store_internal

namespace howdy::native {

	auto VerifyInheritedModelFd(ScopedFd &&fd, uid_t owner_uid)
	    -> std::expected<VerifiedModelFd, SecureOpenError> {
		auto verified = AdoptValidatedFile<ValidatedAccess::kReadOnly>(
		    std::move(fd), {.owner = owner_uid, .allow_empty = false});
		if (!verified) {
			return std::unexpected(verified.error());
		}
		return VerifiedModelFd(std::move(*verified), owner_uid);
	}

	auto OpenUserModelDescriptor(const UserModelLocation &location, const ModelUserName &user)
	    -> std::expected<VerifiedModelFd, UserModelDescriptorError> {
		using user_model_store_internal::CheckNamedModel;
		using user_model_store_internal::OpenReadyModel;

		auto opened = OpenReadyModel(CheckNamedModel(location.models_dir, user, location.owner_uid,
		                                             location.validation_root));
		if (!opened) {
			return std::unexpected(std::move(opened.error()));
		}
		auto checked = VerifyInheritedModelFd(std::move(opened->fd), location.owner_uid);
		if (!checked) {
			return std::unexpected(UserModelDescriptorError{
			    .status = UserModelDescriptorStatus::kInvalidStorage,
			    .error_message =
			        checked.error().kind == SecureOpenErrorKind::kEmptyFile
				        ? std::string(kUserModelFileEmptyMessage) + opened->path.Path().string()
				        : "Failed to verify opened user model file: " +
				              opened->path.Path().string(),
			});
		}
		return std::move(*checked);
	}

}  // namespace howdy::native
