#include "storage/user_model_store.hpp"

#include "base/absolute_path.hpp"
#include "base/user_names.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "storage_readiness/user_model_descriptor.hpp"
#include "storage_readiness/user_model_descriptor/file_checks.hpp"
#include "storage_readiness/user_model_limits.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "support/fd_io.hpp"
#include "support/file_metadata.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"
#include "user_model_codec/internal.hpp"
#include "user_model_store/internal.hpp"

#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include <sys/types.h>

namespace howdy::native {

	namespace {

		using user_model_store_internal::UserModelExpectations;

		constexpr auto kUserModelFileTooLargeMessage =
		    "User model file is too large or unreadable: ";
		constexpr auto kUserModelFileReadFailedMessage = "Failed to read user model file: ";

		auto StoreListFailure(UserModelStatus status, std::string message) -> UserModelListResult {
			return UserModelListResult{
			    .status        = status,
			    .error_message = std::move(message),
			};
		}

		auto InspectFailure(UserModelStatus status, std::string message) -> UserModelInspectResult {
			return UserModelInspectResult{
			    .status        = status,
			    .error_message = std::move(message),
			};
		}

		auto LoadDocumentFromPath(const AbsolutePath          &path,
		                          const UserModelExpectations &expectations, uid_t owner_uid)
		    -> user_model_codec::Document {
			const auto input = OpenReadOnlyNoFollow(path);
			if (!input) {
				const int error_number = input.error();
				if (error_number == ENOENT) {
					return user_model_codec::Document(
					    UserModelListResult{.status = UserModelStatus::kNoModel});
				}
				if (user_model_store_internal::OpenErrorMeansNotRegularFile(error_number)) {
					return user_model_codec::Document{
					    StoreListFailure(UserModelStatus::kInsecurePath,
						                 user_model_store_internal::NotRegularFileMessage(
					                         kUserModelFileLabel, path.Path())),
					};
				}
				return user_model_codec::Document{
				    StoreListFailure(UserModelStatus::kParseError,
					                 user_model_store_internal::WithErrno(
				                         "Failed to open user model file: " + path.Path().string(),
				                         error_number)),
				};
			}
			return user_model_store_internal::LoadDocumentFromFd(*input, path.Path(), expectations,
			                                                     owner_uid);
		}

		auto LoadDocument(const UserModelStoreConfig &config, const ModelUserName &user,
		                  const UserModelExpectations &expectations) -> user_model_codec::Document {
			const auto path_result = user_model_store_internal::CheckReadiness(config, user);
			if (path_result.status != UserModelStatus::kOk) {
				return user_model_codec::Document(
				    StoreListFailure(path_result.status, path_result.error_message));
			}
			if (!path_result.path) {
				return user_model_codec::Document(
				    StoreListFailure(UserModelStatus::kInsecurePath, "Invalid model path"));
			}
			if (config.hooks.before_read_open) {
				config.hooks.before_read_open(path_result.path->Path());
			}
			return LoadDocumentFromPath(*path_result.path, expectations, config.owner_uid);
		}

		auto RemapLoadStatus(UserModelStatus status) -> UserModelStatus {
			if (status == UserModelStatus::kNoModelDirectory) {
				return UserModelStatus::kNoModel;
			}
			if (status == UserModelStatus::kOversized || status == UserModelStatus::kInvalidShape) {
				return UserModelStatus::kParseError;
			}
			return status;
		}

	}  // namespace

	namespace user_model_store_internal {

		auto LoadDocumentFromFd(const ScopedFd &file, const std::filesystem::path &path,
		                        const UserModelExpectations &expectations, uid_t owner_uid)
		    -> user_model_codec::Document {
			const auto validated =
			    ValidateOpenedModelFd(file, path, owner_uid, EmptyModelPolicy::kReject);
			if (!validated) {
				return user_model_codec::Document{
				    StoreListFailure(validated.error().status, validated.error().error_message),
				};
			}
			if (validated->Size() < 0 ||
			    std::cmp_greater(validated->Size(), user_model_limits::kMaxUserModelFileBytes)) {
				return user_model_codec::Document(
				    StoreListFailure(UserModelStatus::kOversized,
					                 std::string(kUserModelFileTooLargeMessage) + path.string()));
			}
			// Read positionally from the start: the offset of an inherited descriptor is shared.
			const auto content = ReadFdToStringBounded({
			    .fd            = file.Get(),
			    .max_bytes     = user_model_limits::kMaxUserModelFileBytes + 1,
			    .reserve_bytes = static_cast<std::size_t>(validated->Size()),
			    .offset        = off_t{0},
			});
			if (content.read_error) {
				return user_model_codec::Document{
				    StoreListFailure(UserModelStatus::kParseError,
					                 std::string(kUserModelFileReadFailedMessage) + path.string()),
				};
			}
			if (content.hit_limit) {
				return user_model_codec::Document{
				    StoreListFailure(UserModelStatus::kOversized,
					                 std::string(kUserModelFileTooLargeMessage) + path.string()),
				};
			}

			return user_model_codec::DecodeDocument(content.output, expectations.backend,
			                                        expectations.model, expectations.strict_shape);
		}

		auto FlattenLoadedModels(user_model_codec::Document &document) -> UserModelLoadResult {
			auto               &entries = document.Result();
			UserModelLoadResult result{
			    .status        = RemapLoadStatus(entries.status),
			    .error_message = entries.error_message,
			};
			if (entries.status != UserModelStatus::kOk) {
				return result;
			}
			std::size_t encoding_count = 0;
			for (const auto &entry : entries.entries) {
				encoding_count += entry.encodings.size();
			}
			result.stored.encodings.reserve(encoding_count);
			result.stored.models.reserve(encoding_count);
			for (auto &entry : entries.entries) {
				for (auto &encoding : entry.encodings) {
					result.stored.encodings.push_back(std::move(encoding));
					result.stored.models.push_back(EncodingModelInfo{
					    .id    = entry.id,
					    .label = entry.label,
					});
				}
			}
			result.status =
			    result.stored.encodings.empty() ? UserModelStatus::kNoModel : UserModelStatus::kOk;
			return result;
		}

	}  // namespace user_model_store_internal

	UserModelStore::UserModelStore(UserModelLocation location)
	    : config_(std::make_shared<const UserModelStoreConfig>(
	          UserModelStoreConfig{std::move(location), {}})) {}

	UserModelStore::UserModelStore(std::shared_ptr<const UserModelStoreConfig> config)
	    : config_(std::move(config)) {}

	auto UserModelStore::OpenRuntimeDescriptor(const ModelUserName &user) const
	    -> UserModelDescriptorResult {
		auto model = OpenUserModelDescriptor(*config_, user);
		if (!model) {
			return {
			    .status        = model.error().status,
			    .error_message = std::move(model.error().error_message),
			};
		}
		return {.status = UserModelDescriptorStatus::kReady, .fd = std::move(*model)};
	}

	auto UserModelStore::Production() -> UserModelStore {
		auto models_dir = ResolveUserModelsDir();
		if (!models_dir) {
			throw std::invalid_argument(
			    "User-model directory must be an absolute path without dot components");
		}
		return UserModelStore({.models_dir = std::move(*models_dir), .owner_uid = 0});
	}

	auto UserModelStore::ListEntries(const ModelUserName &user, const std::string &expected_backend,
	                                 const std::string &expected_model) const
	    -> UserModelListResult {
		const auto  document = LoadDocument(*config_, user,
		                                    {
		                                        .backend      = expected_backend,
		                                        .model        = expected_model,
		                                        .strict_shape = true,
		                                    });
		const auto &entries  = document.Result();
		if (entries.status != UserModelStatus::kOk) {
			return user_model_codec_internal::UserModelListFailure(entries.status,
			                                                       entries.error_message);
		}
		return entries;
	}

	auto UserModelStore::InspectFile(const ModelUserName &user) const -> UserModelInspectResult {
		const auto path_result = user_model_store_internal::CheckReadiness(*config_, user);
		if (path_result.status != UserModelStatus::kOk) {
			return InspectFailure(path_result.status, path_result.error_message);
		}
		if (!path_result.path) {
			return InspectFailure(UserModelStatus::kInsecurePath, "Invalid model path");
		}
		const auto &target       = *path_result.path;
		const auto &display_path = target.Path();
		if (config_->hooks.before_read_open) {
			config_->hooks.before_read_open(display_path);
		}
		const auto input = OpenReadOnlyNoFollow(target);
		if (!input) {
			const int error_number = input.error();
			if (error_number == ENOENT) {
				return InspectFailure(UserModelStatus::kNoModel, {});
			}
			if (user_model_store_internal::OpenErrorMeansNotRegularFile(error_number)) {
				return InspectFailure(UserModelStatus::kInsecurePath,
				                      user_model_store_internal::NotRegularFileMessage(
				                          kUserModelFileLabel, display_path));
			}
			return InspectFailure(UserModelStatus::kParseError,
			                      user_model_store_internal::UserModelInspectionFailedMessage(
			                          display_path, error_number));
		}
		auto validated = user_model_store_internal::ValidateOpenedModelFd(
		    *input, display_path, config_->owner_uid,
		    user_model_store_internal::EmptyModelPolicy::kAccept);
		if (!validated) {
			return InspectFailure(validated.error().status,
			                      std::move(validated.error().error_message));
		}
		return UserModelInspectResult{
		    .status   = UserModelStatus::kOk,
		    .snapshot = user_model_store_internal::SnapshotFromMetadata(*validated),
		};
	}

	auto UserModelStore::LoadModels(const ModelUserName &user, const std::string &expected_backend,
	                                const std::string &expected_model) const
	    -> UserModelLoadResult {
		auto document = LoadDocument(
		    *config_, user,
		    {.backend = expected_backend, .model = expected_model, .strict_shape = false});
		return user_model_store_internal::FlattenLoadedModels(document);
	}

	auto UserModelStore::AppendEntry(const ModelUserName     &user,
	                                 const NewUserModelEntry &new_entry) const
	    -> UserModelMutationResult {
		return user_model_store_internal::AppendEntry(*config_, user, new_entry);
	}

	auto UserModelStore::RemoveEntryIfMatches(const ModelUserName             &user,
	                                          const UserModelEntryExpectation &expected) const
	    -> UserModelMutationResult {
		return user_model_store_internal::RemoveEntryIfMatches(*config_, user, expected);
	}

	auto
	UserModelStore::ClearEntriesIfUnchanged(const ModelUserName         &user,
	                                        const UserModelFileSnapshot &expected_snapshot) const
	    -> UserModelMutationResult {
		return user_model_store_internal::ClearEntriesIfUnchanged(*config_, user,
		                                                          expected_snapshot);
	}

}  // namespace howdy::native
