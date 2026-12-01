#include "storage_readiness/user_model_descriptor.hpp"

#include "base/error_message.hpp"
#include "base/user_names.hpp"
#include "storage_readiness/user_model_descriptor/file_checks.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/user_model_path.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "storage_readiness/verified_model_fd.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <cerrno>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

#include <fcntl.h>

#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::native::user_model_store_internal {

	namespace {

		auto ReadinessFailure(UserModelStatus status, std::string message,
		                      std::filesystem::path path = {}) -> UserModelReadinessResult {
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

	auto SnapshotFromStat(const struct stat &st) -> UserModelFileSnapshot {
		return UserModelFileSnapshot{
		    .dev            = static_cast<std::uint64_t>(st.st_dev),
		    .inode          = static_cast<std::uint64_t>(st.st_ino),
		    .size           = static_cast<std::uintmax_t>(st.st_size),
		    .mtime_seconds  = static_cast<std::int64_t>(st.st_mtim.tv_sec),
		    .mtime_nanosecs = static_cast<std::int64_t>(st.st_mtim.tv_nsec),
		    .ctime_seconds  = static_cast<std::int64_t>(st.st_ctim.tv_sec),
		    .ctime_nanosecs = static_cast<std::int64_t>(st.st_ctim.tv_nsec),
		};
	}

	auto ValidateOpenedModelFd(int fd, const std::filesystem::path &path, uid_t owner_uid,
	                           EmptyModelPolicy empty_policy) -> ValidatedModelFd {
		struct stat opened_file{};
		if (fd < 0 || fstat(fd, &opened_file) != 0) {
			const int error_number = fd < 0 ? EBADF : errno;
			return {
			    .status        = UserModelStatus::kParseError,
			    .error_message = UserModelInspectionFailedMessage(path, error_number),
			};
		}
		const auto security = CheckSecurePathStat(opened_file, SecurePathKind::kRegularFile, path,
		                                          kUserModelFileLabel, owner_uid);
		if (!security.ok) {
			return {
			    .status        = UserModelStatus::kInsecurePath,
			    .error_message = security.error_message,
			};
		}
		// No writer leaves an empty model: a first model is linked in whole at commit, and
		// commits never truncate. An empty file is damaged storage, such as a placeholder an
		// older version left behind, and is reported by name rather than as unparsable JSON.
		if (opened_file.st_size == 0 && empty_policy == EmptyModelPolicy::kReject) {
			return {
			    .status        = UserModelStatus::kParseError,
			    .error_message = std::string(kUserModelFileEmptyMessage) + path.string(),
			};
		}
		return {
		    .status    = UserModelStatus::kOk,
		    .file_stat = opened_file,
		};
	}

	namespace {

		auto CheckNamedModel(const std::filesystem::path &models_dir, const ModelUserName &user,
		                     uid_t                                         owner_uid,
		                     const file_security_internal::ValidationRoot &validation_root)
		    -> UserModelReadinessResult {
			const auto model_path = ResolveUserModelPath(models_dir, user);
			if (!model_path) {
				return ReadinessFailure(UserModelStatus::kInvalidUser, kInvalidUserNameMessage);
			}

			const auto directory_security = CheckSecureRootOwnedDirectoryTree(
			    models_dir, kUserModelsDirectoryLabel, owner_uid, validation_root);
			if (!directory_security.ok) {
				if (directory_security.error_code == ENOENT) {
					return ReadinessFailure(UserModelStatus::kNoModelDirectory, {}, *model_path);
				}
				if (directory_security.error_code != 0) {
					return ReadinessFailure(UserModelStatus::kParseError,
					                        directory_security.error_message, *model_path);
				}
				return ReadinessFailure(UserModelStatus::kInsecurePath,
				                        directory_security.error_message, *model_path);
			}

			const auto file_security =
			    CheckSecureRootOwnedFile(*model_path, kUserModelFileLabel, owner_uid);
			if (!file_security.ok) {
				if (file_security.error_code == ENOENT) {
					return ReadinessFailure(UserModelStatus::kNoModel, {}, *model_path);
				}
				if (file_security.error_code != 0) {
					return ReadinessFailure(UserModelStatus::kParseError,
					                        file_security.error_message, *model_path);
				}
				return ReadinessFailure(UserModelStatus::kInsecurePath, file_security.error_message,
				                        *model_path);
			}

			return UserModelReadinessResult{
			    .status = UserModelStatus::kOk,
			    .path   = *model_path,
			};
		}

		struct OpenedModel {
			ScopedFd              fd;
			std::filesystem::path path;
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

			constexpr int open_flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
			ScopedFd      model(open(readiness.path.c_str(), open_flags));
			if (!model.Valid()) {
				const int error_number = errno;
				if (error_number == ENOENT) {
					return DescriptorFailure(UserModelDescriptorStatus::kMissing);
				}
				return DescriptorFailure(
				    UserModelDescriptorStatus::kInvalidStorage,
				    WithErrno("Failed to open user model file: " + readiness.path.string(),
					          error_number));
			}
			return OpenedModel{.fd = std::move(model), .path = std::move(readiness.path)};
		}

	}  // namespace

	auto CheckReadiness(const LegacyUserModelLocation &config, const std::string &user)
	    -> UserModelReadinessResult {
		const auto name = ModelUserName::Parse(user);
		if (!name) {
			return ReadinessFailure(UserModelStatus::kInvalidUser, kInvalidUserNameMessage);
		}
		return CheckNamedModel(config.models_dir, *name, config.owner_uid, config.validation_root);
	}

}  // namespace howdy::native::user_model_store_internal

namespace howdy::native {

	auto OpenUserModelDescriptor(const LegacyUserModelLocation &location, const std::string &user)
	    -> UserModelDescriptorResult {
		using user_model_store_internal::CheckReadiness;
		using user_model_store_internal::EmptyModelPolicy;
		using user_model_store_internal::OpenReadyModel;
		using user_model_store_internal::ValidateOpenedModelFd;

		auto opened = OpenReadyModel(CheckReadiness(location, user));
		if (!opened) {
			return {
			    .status        = opened.error().status,
			    .error_message = std::move(opened.error().error_message),
			};
		}
		auto validated = ValidateOpenedModelFd(opened->fd.Get(), opened->path, location.owner_uid,
		                                       EmptyModelPolicy::kReject);
		if (validated.status != UserModelStatus::kOk) {
			return {.error_message = std::move(validated.error_message)};
		}
		return {.status = UserModelDescriptorStatus::kReady, .fd = std::move(opened->fd)};
	}

	auto VerifyInheritedModelFd(ScopedFd &&fd, uid_t owner_uid)
	    -> std::expected<VerifiedModelFd, SecureOpenError> {
		auto verified = AdoptValidatedFile<ValidatedAccess::kReadOnly>(
		    std::move(fd), {.owner = owner_uid, .allow_empty = false});
		if (!verified) {
			return std::unexpected(verified.error());
		}
		return VerifiedModelFd(std::move(*verified));
	}

	auto OpenUserModelDescriptor(const UserModelLocation &location, const ModelUserName &user)
	    -> std::expected<VerifiedModelFd, UserModelDescriptorError> {
		using user_model_store_internal::CheckNamedModel;
		using user_model_store_internal::OpenReadyModel;

		auto opened = OpenReadyModel(CheckNamedModel(location.models_dir.Path(), user,
		                                             location.owner_uid, location.validation_root));
		if (!opened) {
			return std::unexpected(std::move(opened.error()));
		}
		auto checked = VerifyInheritedModelFd(std::move(opened->fd), location.owner_uid);
		if (!checked) {
			return std::unexpected(UserModelDescriptorError{
			    .status = UserModelDescriptorStatus::kInvalidStorage,
			    .error_message =
			        "Failed to verify opened user model file: " + opened->path.string(),
			});
		}
		return std::move(*checked);
	}

}  // namespace howdy::native
