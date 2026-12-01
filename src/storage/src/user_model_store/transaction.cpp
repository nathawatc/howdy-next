#include "base/absolute_path.hpp"
#include "base/path_component.hpp"
#include "base/state_trace.hpp"
#include "base/user_names.hpp"
#include "internal.hpp"
#include "storage/user_model_store.hpp"
#include "storage_readiness/user_model_descriptor/file_checks.hpp"
#include "storage_readiness/user_model_limits.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"
#include "support/file_metadata.hpp"
#include "support/file_security.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"
#include "user_model_codec/internal.hpp"
#include "user_model_store/store_hooks.hpp"
#include "user_model_store/transaction_states.hpp"

#include <cerrno>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <sys/types.h>

namespace howdy::native::user_model_store_internal {

	auto TransactionTraceSink() noexcept -> StateTraceSink & {
		static constinit thread_local StateTraceSink sink;
		return sink;
	}

	namespace {

		constexpr mode_t kUserModelFileMode = 0600;
		// Root-only: a user who can open the lock file can hold it and stall every writer.
		constexpr std::string_view kUserModelTempPrefix    = ".howdy-user-model-";
		constexpr std::string_view kUserModelsLockFileName = ".howdy-writers.lock";
		// Where a removal moves the model before unlinking it. A fixed short name, not one
		// derived from the model's, so a model name near NAME_MAX still fits; writers hold the
		// namespace lock and a removal frees the name first, so only one removal uses it.
		constexpr std::string_view kUserModelRemovalName = ".howdy-user-model-removed";

		auto MutationFailure(UserModelStatus status, std::string message)
		    -> UserModelMutationResult {
			return UserModelMutationResult{
			    .status        = status,
			    .error_message = std::move(message),
			};
		}

		auto ModelChangedFailure() -> UserModelMutationResult {
			return MutationFailure(UserModelStatus::kModelChanged,
			                       std::string(kUserModelChangedMessage));
		}

		// A symlink counts as something at the path even if its target is absent.
		auto PathStillMatches(const std::filesystem::path &path, const ScopedFd *file)
		    -> std::expected<bool, int> {
			const auto parsed = AbsolutePath::Parse(path.native());
			if (!parsed) {
				return std::unexpected(EINVAL);
			}
			const auto named = InspectPathNoFollow(*parsed);
			if (!named) {
				if (named.error() == ENOENT) {
					return file == nullptr;
				}
				return std::unexpected(named.error());
			}
			if (file == nullptr) {
				return false;
			}
			const auto opened = InspectOpenFile(*file);
			if (!opened) {
				return std::unexpected(opened.error());
			}
			return named->MatchesFile(*opened);
		}

		// The commit result when `path` may no longer name `fd`: changed when it does not, and
		// not committed when that cannot be told. nullopt when it still does.
		auto IdentityFailure(const std::filesystem::path &path, const ScopedFd *fd)
		    -> std::optional<AtomicFileCommitResult> {
			const auto unchanged = PathStillMatches(path, fd);
			if (!unchanged.has_value()) {
				return AtomicFileCommitResult::kNotCommitted;
			}
			if (!*unchanged) {
				return AtomicFileCommitResult::kDestinationChanged;
			}
			return std::nullopt;
		}

		// A test hook's injected errno stands in for the rename.
		auto RenameUnlessInjected(const RenamePaths &paths, AtomicRenameMode mode,
		                          std::optional<int> injected_errno) -> AtomicRenameResult {
			if (injected_errno.has_value()) {
				return AtomicRenameResultForErrno(*injected_errno);
			}
			return AtomicRename(paths, mode);
		}

		auto SyncModelsDirectory(const std::filesystem::path &path, const StoreHooks &hooks)
		    -> bool {
			return !hooks.fail_parent_sync && SyncParentDirectory(path);
		}

		auto CleanupStaleWriteArtifacts(const std::filesystem::path &path) -> bool {
			std::error_code ec;
			for (std::filesystem::directory_iterator entries(path.parent_path(), ec), end;
			     !ec && entries != end; entries.increment(ec)) {
				const auto filename = entries->path().filename().string();
				if (filename.starts_with(kUserModelTempPrefix)) {
					const auto target = AbsolutePath::Parse(entries->path().native());
					if (!target || !UnlinkFile(*target)) {
						return false;
					}
				}
			}
			return !ec;
		}

		// Staging refuses a destination that is not a regular file. Such an entry was put at the
		// path since the open, so the model changed. A regular file put there passes staging and
		// is caught at commit instead, so a staging failure with one there has another cause.
		auto StagingFailureResult(const std::filesystem::path &path) -> AtomicFileCommitResult {
			const auto target = AbsolutePath::Parse(path.native());
			const auto named  = target ? InspectPathNoFollow(*target) : std::unexpected(EINVAL);
			return named && !named->IsRegular() ? AtomicFileCommitResult::kDestinationChanged
			                                    : AtomicFileCommitResult::kNotCommitted;
		}

		auto AbortStagedWrite(StagedFile &staged, AtomicFileCommitResult result)
		    -> AtomicFileCommitResult {
			staged.Cleanup();
			TraceTransaction<kStaged, kWriteAborted>();
			return result;
		}

		template <TransactionState from>
		auto SyncCommittedMutation(const std::filesystem::path &path, const StoreHooks &hooks)
		    -> AtomicFileCommitResult {
			if (SyncModelsDirectory(path, hooks)) {
				TraceTransaction<from, kDurable>();
				return AtomicFileCommitResult::kCommitted;
			}
			TraceTransaction<from, kDurabilityUncertain>();
			return AtomicFileCommitResult::kCommittedSyncFailed;
		}

		// Links a first model in with RENAME_NOREPLACE through InstallStagedFile, with the
		// store's hooks standing in for the rename and the parent sync.
		auto CommitFirstModel(StagedFile &staged, const std::filesystem::path &path,
		                      const StoreHooks &hooks) -> AtomicFileCommitResult {
			return InstallStagedFile(
			    staged, path,
			    [&hooks](const std::filesystem::path &destination) -> bool {
				    return SyncModelsDirectory(destination, hooks);
			    },
			    AtomicFileInstallPolicy::kNoReplaceExisting,
			    [&hooks](const RenamePaths &paths, AtomicRenameMode mode) -> AtomicRenameResult {
				    return RenameUnlessInjected(paths, mode, hooks.create_errno);
			    });
		}

		// A failure leaves the staged file to the caller's StagedFile, which removes it before the
		// namespace lock is released, except when the state is uncertain: then it stays on disk.
		auto ExchangeStagedModel(StagedFile &staged, const std::filesystem::path &path,
		                         const ScopedFd *opened_fd, const StoreHooks &hooks)
		    -> AtomicFileCommitResult {
			const auto exchange_result =
			    RenameUnlessInjected({.from = staged.Path(), .to = path},
				                     AtomicRenameMode::kExchange, hooks.exchange_errno);
			if (exchange_result != AtomicRenameResult::kSuccess) {
				// A model removed after the identity check fails the exchange (ENOENT); report
				// that as a changed model, not a write failure. A replaced model does not fail
				// it, and is caught by the check after the exchange.
				const auto failure = exchange_result == AtomicRenameResult::kFailed
				                         ? IdentityFailure(path, opened_fd)
				                         : std::nullopt;
				if (failure == AtomicFileCommitResult::kDestinationChanged) {
					return AbortStagedWrite(staged, *failure);
				}
				return AbortStagedWrite(staged, FailedAtomicRenameCommitResult(exchange_result));
			}
			TraceTransaction<kStaged, kExchanged>();
			// The exchange must have swapped out the opened model. If another actor replaced it
			// after the identity check, exchange back and sync the directory before unlinking the
			// staged file so a crash cannot leave the replacement under the staged name.
			if (const auto failure = IdentityFailure(staged.Path(), opened_fd);
			    failure.has_value()) {
				if (RenameUnlessInjected(
				        {.from = staged.Path(), .to = path}, AtomicRenameMode::kExchange,
				        hooks.rollback_exchange_errno) == AtomicRenameResult::kSuccess &&
				    SyncModelsDirectory(path, hooks)) {
					staged.Cleanup();
					TraceTransaction<kExchanged, kRestored>();
					return *failure;
				}
				staged.Disarm();
				TraceTransaction<kExchanged, kStateUncertain>();
				return AtomicFileCommitResult::kStateUncertain;
			}

			// Exchange commits the canonical write; old-file removal is cleanup only.
			if (!hooks.fail_write_cleanup) {
				if (const auto target = AbsolutePath::Parse(staged.Path().native())) {
					[[maybe_unused]] const auto removed = UnlinkFile(*target);
				}
			}
			staged.Disarm();
			return SyncCommittedMutation<kExchanged>(path, hooks);
		}

		struct NamespaceLocked {
			ValidatedLock                                               lock;
			std::optional<ValidatedFileFd<ValidatedAccess::kReadWrite>> file;
		};

		auto ModelDescriptor(const NamespaceLocked &opened) noexcept -> const ScopedFd * {
			return opened.file ? &opened.file->Descriptor() : nullptr;
		}

		struct ModelRevalidated {
			AbsolutePath    path;
			NamespaceLocked opened;
		};

		struct ReplacementStaged {
			StagedFile file;
		};

		auto StageModelReplacement(const ModelRevalidated           &target,
		                           const user_model_codec::Document &document,
		                           const StoreHooks                 &hooks)
		    -> std::expected<ReplacementStaged, AtomicFileCommitResult> {
			const auto &path = target.path.Path();
			TraceTransaction<kDecided, kWritePending>();
			const bool creating   = !target.opened.file;
			const auto serialized = user_model_codec::SerializeDocument(document);
			if (!serialized.has_value() ||
			    serialized->size() > user_model_limits::kMaxUserModelFileBytes ||
			    !CleanupStaleWriteArtifacts(path)) {
				TraceTransaction<kWritePending, kRefused>();
				return std::unexpected(AtomicFileCommitResult::kNotCommitted);
			}
			if (hooks.before_write_staging) {
				hooks.before_write_staging(path);
			}
			// A first model takes the default owner and mode, never those of a file that
			// appeared at the path since the open.
			auto staged = PrepareStagedFile(path, kUserModelTempPrefix, kUserModelFileMode,
			                                creating ? StagedFileMetadataPolicy::kUseDefaultMode
			                                         : StagedFileMetadataPolicy::kPreserveExisting,
			                                StagedFileParentPolicy::kRequireExisting);
			if (!staged.has_value()) {
				TraceTransaction<kWritePending, kRefused>();
				return std::unexpected(StagingFailureResult(path));
			}
			TraceTransaction<kWritePending, kStaged>();
			if (hooks.fail_write || !WriteAllToFd(staged->Fd().Get(), *serialized)) {
				return std::unexpected(
				    AbortStagedWrite(*staged, AtomicFileCommitResult::kNotCommitted));
			}
			if (hooks.fail_fsync || !SyncFd(staged->Fd().Get())) {
				return std::unexpected(
				    AbortStagedWrite(*staged, AtomicFileCommitResult::kNotCommitted));
			}
			return ReplacementStaged{.file = std::move(*staged)};
		}

		// The original descriptor stays open through the exchange and the identity check. A
		// first model commits with no-replace so a newly occupied target cannot be overwritten.
		auto CommitModelReplacement(const ModelRevalidated &target, ReplacementStaged replacement,
		                            const StoreHooks &hooks) -> AtomicFileCommitResult {
			const auto &path      = target.path.Path();
			const auto *opened_fd = ModelDescriptor(target.opened);
			const bool  creating  = opened_fd == nullptr;
			if (hooks.before_write_commit) {
				hooks.before_write_commit(path);
			}
			if (!creating) {
				if (const auto failure = IdentityFailure(path, opened_fd); failure.has_value()) {
					return AbortStagedWrite(replacement.file, *failure);
				}
			}
			// Runs on both paths: the last hook before the exchange or the no-replace link.
			if (hooks.after_write_identity_check) {
				hooks.after_write_identity_check(path);
			}
			if (creating) {
				const auto result = CommitFirstModel(replacement.file, path, hooks);
				if (result == AtomicFileCommitResult::kCommitted) {
					TraceTransaction<kStaged, kDurable>();
				} else if (result == AtomicFileCommitResult::kCommittedSyncFailed) {
					TraceTransaction<kStaged, kDurabilityUncertain>();
				} else {
					TraceTransaction<kStaged, kWriteAborted>();
				}
				return result;
			}
			if (!replacement.file.Fd().Close()) {
				return AbortStagedWrite(replacement.file, AtomicFileCommitResult::kNotCommitted);
			}
			return ExchangeStagedModel(replacement.file, path, opened_fd, hooks);
		}

		// Returns a file a removal moved aside to `path`, then syncs the directory so a crash
		// cannot leave it under the staged name the next write removes. `result` once both
		// are done; the state is uncertain when either fails, since the move aside is the
		// commit and may be what reaches the disk.
		auto MoveAsideBack(const std::filesystem::path &aside, const std::filesystem::path &path,
		                   AtomicFileCommitResult result, const StoreHooks &hooks)
		    -> AtomicFileCommitResult {
			if (AtomicRename({.from = aside, .to = path}, AtomicRenameMode::kNoReplace) !=
			        AtomicRenameResult::kSuccess ||
			    !SyncModelsDirectory(path, hooks)) {
				TraceTransaction<kMovedAside, kStateUncertain>();
				return AtomicFileCommitResult::kStateUncertain;
			}
			TraceTransaction<kMovedAside, kRestored>();
			return result;
		}

		// Removes the model `fd` names. The model is moved aside first and checked there, so
		// what gets unlinked is known to be the opened model: a file another actor put at the
		// path after the identity check is moved back and reported as a changed model, as the
		// exchange's own check does for an update. The move aside is the commit; a crash after
		// it leaves only a staged-prefix file that the next write removes.
		auto RemoveOpenedFile(const std::filesystem::path &path, const ScopedFd *fd,
		                      const StoreHooks &hooks) -> AtomicFileCommitResult {
			TraceTransaction<kDecided, kRemoving>();
			if (fd == nullptr) {
				TraceTransaction<kRemoving, kRefused>();
				return AtomicFileCommitResult::kNotCommitted;
			}
			if (const auto failure = IdentityFailure(path, fd); failure.has_value()) {
				TraceTransaction<kRemoving, kRefused>();
				return *failure;
			}
			if (hooks.before_delete_commit) {
				hooks.before_delete_commit(path);
			}
			static_assert(kUserModelRemovalName.starts_with(kUserModelTempPrefix),
			              "the next write must remove a removal a crash left behind");
			const auto aside = path.parent_path() / kUserModelRemovalName;
			// Free the aside name, which only a removal a crash interrupted can still hold.
			const auto target = AbsolutePath::Parse(aside.native());
			if (!target) {
				TraceTransaction<kRemoving, kRefused>();
				return AtomicFileCommitResult::kNotCommitted;
			}
			const auto cleanup = UnlinkFile(*target);
			if (!cleanup && cleanup.error() != ENOENT) {
				TraceTransaction<kRemoving, kRefused>();
				return AtomicFileCommitResult::kNotCommitted;
			}
			const auto move_result =
			    AtomicRename({.from = path, .to = aside}, AtomicRenameMode::kNoReplace);
			if (move_result != AtomicRenameResult::kSuccess) {
				// Removed or replaced since the identity check: the model changed.
				if (const auto failure = IdentityFailure(path, fd);
				    failure == AtomicFileCommitResult::kDestinationChanged) {
					TraceTransaction<kRemoving, kRefused>();
					return *failure;
				}
				// The aside name taken (EEXIST) leaves the model untouched; it did not change.
				TraceTransaction<kRemoving, kRefused>();
				return move_result == AtomicRenameResult::kDestinationExists
				           ? AtomicFileCommitResult::kNotCommitted
						   : FailedAtomicRenameCommitResult(move_result);
			}
			TraceTransaction<kRemoving, kMovedAside>();
			if (const auto failure = IdentityFailure(aside, fd); failure.has_value()) {
				return MoveAsideBack(aside, path, *failure, hooks);
			}
			// Unlink the opened model. If that fails, move it back rather than report a removal
			// while its data stays on disk under a staged name.
			const auto removed = hooks.fail_delete_unlink
			                         ? std::expected<void, int>(std::unexpected(EACCES))
			                         : UnlinkFile(*target);
			if (!removed && removed.error() != ENOENT) {
				return MoveAsideBack(aside, path, AtomicFileCommitResult::kNotCommitted, hooks);
			}
			return SyncCommittedMutation<kMovedAside>(path, hooks);
		}

		auto OpenFailure(UserModelStatus status, std::string message)
		    -> std::unexpected<ModelFdError> {
			return std::unexpected(
			    ModelFdError{.status = status, .error_message = std::move(message)});
		}

		auto ModelNamespaceLockPath(const UserModelLocation &location) -> std::filesystem::path {
			return location.models_dir.Path() / kUserModelsLockFileName;
		}

		auto LockModelNamespace(const UserModelLocation &location, const PathComponent &name)
		    -> std::expected<ValidatedLock, ModelFdError> {
			// The helper hands users read-only model fds. Lock a separate 0600 entry so a
			// reader cannot block all writers by taking an exclusive model lock (INV-STO-001).
			const auto lock_path = ModelNamespaceLockPath(location);
			const auto directory = OpenValidatedDirectory(
			    location.models_dir, {.owner = location.owner_uid}, location.validation_root);
			if (!directory) {
				const auto error = directory.error();
				if (error.error_number == ENOENT || error.error_number == ENOTDIR) {
					return OpenFailure(UserModelStatus::kModelChanged,
					                   std::string(kUserModelChangedMessage));
				}
				return OpenFailure(
				    error.kind == SecureOpenErrorKind::kSystem ? UserModelStatus::kLockFailed
					                                           : UserModelStatus::kInsecurePath,
				    DescribeSecureOpenError(error, kUserModelsDirectoryLabel,
					                        location.models_dir.Path(), location.owner_uid));
			}
			constexpr mode_t forbidden_mode = 0077;
			auto             lock           = AcquireValidatedLock(
			    *directory, name, {.owner = location.owner_uid, .forbidden_mode = forbidden_mode});
			if (lock) {
				return std::move(*lock);
			}
			const auto error = lock.error();
			using enum SecureOpenErrorKind;
			if (error.kind == kPathReplaced || error.kind == kUnlinked ||
			    error.error_number == ENOENT || error.error_number == ENOTDIR) {
				return OpenFailure(UserModelStatus::kModelChanged,
				                   std::string(kUserModelChangedMessage));
			}
			if (OpenErrorMeansNotRegularFile(error.error_number) || error.kind == kWrongType) {
				return OpenFailure(UserModelStatus::kInsecurePath,
				                   NotRegularFileMessage(kUserModelLockFileLabel, lock_path));
			}
			if (error.kind == kForbiddenMode) {
				return OpenFailure(
				    UserModelStatus::kInsecurePath,
				    std::string(kUserModelLockFileLabel) +
				        " must not be accessible by group or others: " + lock_path.string());
			}
			if (error.kind == kSystem) {
				return OpenFailure(UserModelStatus::kLockFailed,
				                   WithErrno("Failed to lock user models: " + lock_path.string(),
				                             error.error_number));
			}
			return OpenFailure(UserModelStatus::kInsecurePath,
			                   DescribeSecureOpenError(error, kUserModelLockFileLabel, lock_path,
			                                           location.owner_uid));
		}

		// Never creates the model: a first model is linked in whole at commit. A model that is
		// missing is no failure when `allow_missing`, and kNoModel otherwise.
		auto LockNamespaceAndOpenModelFile(const UserModelLocation &location,
		                                   const PathComponent     &lock_name,
		                                   const AbsolutePath &target, bool allow_missing)
		    -> std::expected<NamespaceLocked, ModelFdError> {
			auto lock = LockModelNamespace(location, lock_name);
			if (!lock) {
				return std::unexpected(std::move(lock.error()));
			}
			NamespaceLocked opened{.lock = std::move(*lock), .file = {}};
			const auto     &path = target.Path();
			auto            fd   = OpenReadWriteNoFollow(target);
			if (!fd) {
				const int error_number = fd.error();
				if (error_number == ENOENT) {
					if (allow_missing) {
						return opened;
					}
					return OpenFailure(UserModelStatus::kNoModel, {});
				}
				if (OpenErrorMeansNotRegularFile(error_number)) {
					return OpenFailure(UserModelStatus::kInsecurePath,
					                   NotRegularFileMessage(kUserModelFileLabel, path));
				}
				return OpenFailure(
				    UserModelStatus::kLockFailed,
				    WithErrno("Failed to open user model file: " + path.string(), error_number));
			}
			auto validated = AdoptValidatedFile<ValidatedAccess::kReadWrite>(
			    std::move(*fd), {.owner = location.owner_uid});
			if (!validated) {
				const auto error = validated.error();
				if (error.kind == SecureOpenErrorKind::kSystem) {
					return OpenFailure(UserModelStatus::kParseError,
					                   UserModelInspectionFailedMessage(path, error.error_number));
				}
				return OpenFailure(
				    UserModelStatus::kInsecurePath,
				    DescribeSecureOpenError(error, kUserModelFileLabel, path, location.owner_uid));
			}
			opened.file.emplace(std::move(*validated));
			return opened;
		}

		struct PathRecheck {
			UserModelStatus status = UserModelStatus::kOk;
			std::string     error_message;
		};

		// After the lock and the second path check: the path must still name the opened model,
		// or still be free when there was none (-1). Only a path that names another file, or
		// none, is a changed model; any other failure is reported as one to inspect.
		auto RecheckOpenedPath(const std::filesystem::path &path, const ScopedFd *fd)
		    -> PathRecheck {
			const auto unchanged = PathStillMatches(path, fd);
			if (!unchanged.has_value()) {
				return PathRecheck{
				    .status        = UserModelStatus::kParseError,
				    .error_message = UserModelInspectionFailedMessage(path, unchanged.error()),
				};
			}
			if (!*unchanged) {
				return PathRecheck{
				    .status        = UserModelStatus::kModelChanged,
				    .error_message = std::string(kUserModelChangedMessage),
				};
			}
			return {};
		}

		auto CommitFailure(AtomicFileCommitResult result, UserModelStatus failure_status,
		                   std::string failure_message, std::string committed_message,
		                   UserModelEntry entry = {}, bool removed_last = false)
		    -> UserModelMutationResult {
			if (result == AtomicFileCommitResult::kAtomicRenameUnsupported) {
				return MutationFailure(
				    UserModelStatus::kAtomicExchangeUnsupported,
				    "Cannot change user model file: the filesystem or kernel does not support the "
				    "atomic rename (renameat2) it needs; no changes were made");
			}
			// A first model's path taken, or an existing model replaced, since the open.
			if (result == AtomicFileCommitResult::kDestinationExists ||
			    result == AtomicFileCommitResult::kDestinationChanged) {
				return ModelChangedFailure();
			}
			// Either a rollback after a concurrent change failed, or a removal could not
			// durably restore the model it moved aside.
			if (result == AtomicFileCommitResult::kStateUncertain) {
				return UserModelMutationResult{
				    .status        = UserModelStatus::kCommitStateUncertain,
				    .error_message = "User model commit could not be cleanly rolled back; inspect "
				                     "state before retrying",
				};
			}
			if (result == AtomicFileCommitResult::kCommittedSyncFailed) {
				return UserModelMutationResult{
				    .status        = UserModelStatus::kDurabilityUncertain,
				    .error_message = std::move(committed_message),
				    .entry         = std::move(entry),
				    .removed_last  = removed_last,
				};
			}
			return MutationFailure(failure_status, std::move(failure_message));
		}

		class UserModelStoreTransaction {
		public:
			UserModelStoreTransaction(ModelRevalidated target, StoreHooks hooks)
			    : target_(std::move(target))
			    , hooks_(std::move(hooks)) {}

			UserModelStoreTransaction(const UserModelStoreTransaction &) = delete;
			auto operator=(const UserModelStoreTransaction &)
			    -> UserModelStoreTransaction &                               = delete;
			UserModelStoreTransaction(UserModelStoreTransaction &&) noexcept = default;
			auto operator=(UserModelStoreTransaction &&) noexcept
			    -> UserModelStoreTransaction & = default;
			~UserModelStoreTransaction()       = default;

			[[nodiscard]] auto WriteDocument(const user_model_codec::Document &document) const
			    -> AtomicFileCommitResult {
				if (target_.opened.lock.Get() < 0) {
					TraceTransaction<kDecided, kRefused>();
					return AtomicFileCommitResult::kNotCommitted;
				}
				auto replacement = StageModelReplacement(target_, document, hooks_);
				if (!replacement) {
					return replacement.error();
				}
				return CommitModelReplacement(target_, std::move(*replacement), hooks_);
			}

			[[nodiscard]] auto RemoveFile() const -> AtomicFileCommitResult {
				if (target_.opened.lock.Get() < 0) {
					TraceTransaction<kDecided, kRefused>();
					return AtomicFileCommitResult::kNotCommitted;
				}
				return RemoveOpenedFile(target_.path.Path(), ModelDescriptor(target_.opened),
				                        hooks_);
			}

		private:
			ModelRevalidated target_;
			StoreHooks       hooks_;
		};

		auto IsMissingModelStatus(UserModelStatus status) -> bool {
			return Classify(status) == UserModelOutcome::kAbsent;
		}

		auto MapMutationStepFailure(UserModelStatus status, std::string message, bool allow_missing)
		    -> UserModelMutationResult {
			if (!allow_missing && IsMissingModelStatus(status)) {
				return ModelChangedFailure();
			}
			return MutationFailure(status, std::move(message));
		}

		constexpr mode_t kUserModelsDirMode = 0750;

		// A writer's path walk. An append may create the models directory before the lock; every
		// other step uses the read-only CheckReadiness.
		auto ResolveWritablePath(const UserModelStoreConfig &config, const ModelUserName &user,
		                         bool create_directory) -> UserModelReadinessResult {
			auto resolved = CheckReadiness(config, user);
			if (!create_directory) {
				return resolved;
			}
			if (resolved.status == UserModelStatus::kNoModel) {
				return UserModelReadinessResult{
				    .status = UserModelStatus::kOk,
				    .path   = std::move(resolved.path),
				};
			}
			if (resolved.status != UserModelStatus::kNoModelDirectory) {
				return resolved;
			}

			const auto create_result = CreateSecureDirectoryTree(
			    config.models_dir.Path(), kUserModelsDirectoryLabel, kUserModelsDirMode, 0700,
			    config.owner_uid, config.validation_root);
			if (!create_result.ok) {
				return UserModelReadinessResult{
				    .status        = create_result.error_code == 0
					                     ? UserModelStatus::kInsecurePath
					                     : UserModelStatus::kDirectoryCreateFailed,
				    .error_message = create_result.error_code == 0
					                     ? create_result.error_message
					                     : "Failed to create secure user models directory: " +
					                           config.models_dir.Path().string(),
				};
			}

			// Re-run the same lstat-based walk readers use. A free model path is no failure here;
			// a models directory gone since CreateSecureDirectoryTree was removed under this
			// writer.
			resolved = CheckReadiness(config, user);
			if (resolved.status == UserModelStatus::kNoModel) {
				return UserModelReadinessResult{
				    .status = UserModelStatus::kOk,
				    .path   = std::move(resolved.path),
				};
			}
			if (resolved.status == UserModelStatus::kNoModelDirectory) {
				return UserModelReadinessResult{
				    .status        = UserModelStatus::kModelChanged,
				    .error_message = std::string(kUserModelChangedMessage),
				};
			}
			return resolved;
		}

		auto LockAndRevalidateForMutation(const UserModelStoreConfig &config,
		                                  const ModelUserName &user, bool allow_missing)
		    -> std::expected<ModelRevalidated, UserModelMutationResult> {
			const auto path_result = ResolveWritablePath(config, user, allow_missing);
			if (path_result.status != UserModelStatus::kOk) {
				return std::unexpected(MapMutationStepFailure(
				    path_result.status, path_result.error_message, allow_missing));
			}
			if (!path_result.path) {
				return std::unexpected(
				    MutationFailure(UserModelStatus::kInsecurePath, "Invalid model path"));
			}
			const auto &path = *path_result.path;
			if (config.hooks.before_lock) {
				config.hooks.before_lock(path.Path());
			}
			const auto lock_name = PathComponent::Parse(kUserModelsLockFileName);
			if (!lock_name) {
				return std::unexpected(
				    MutationFailure(UserModelStatus::kLockFailed, "Invalid model lock name"));
			}
			auto opened_model =
			    LockNamespaceAndOpenModelFile(config, *lock_name, path, allow_missing);
			if (!opened_model) {
				return std::unexpected(MapMutationStepFailure(
				    opened_model.error().status, std::move(opened_model.error().error_message),
				    allow_missing));
			}
			if (config.hooks.after_lock_before_revalidate) {
				config.hooks.after_lock_before_revalidate(path.Path());
			}

			// Never create the models directory after the lock: one missing now was removed under
			// this writer, so its lock no longer serializes anything.
			const auto secured_path = CheckReadiness(config, user);
			if (secured_path.status == UserModelStatus::kNoModelDirectory) {
				return std::unexpected(ModelChangedFailure());
			}
			if (secured_path.status != UserModelStatus::kOk &&
			    (!allow_missing || secured_path.status != UserModelStatus::kNoModel)) {
				return std::unexpected(MapMutationStepFailure(
				    secured_path.status, secured_path.error_message, allow_missing));
			}

			const auto lock_still_held =
			    opened_model->lock.StillNamedAt(config.models_dir, *lock_name);
			if (!lock_still_held.has_value()) {
				return std::unexpected(
				    MutationFailure(UserModelStatus::kParseError,
					                UserModelInspectionFailedMessage(ModelNamespaceLockPath(config),
					                                                 lock_still_held.error())));
			}
			if (!*lock_still_held) {
				return std::unexpected(ModelChangedFailure());
			}
			if (auto recheck = RecheckOpenedPath(path.Path(), ModelDescriptor(*opened_model));
			    recheck.status != UserModelStatus::kOk) {
				return std::unexpected(
				    MutationFailure(recheck.status, std::move(recheck.error_message)));
			}
			return ModelRevalidated{.path = path, .opened = std::move(*opened_model)};
		}

		auto PopulateMutationContext(const UserModelStoreConfig  &config,
		                             const std::filesystem::path &path, const ScopedFd *opened_fd,
		                             const MutationOptions &options, MutationContext *context)
		    -> std::optional<UserModelMutationResult> {
			const bool allow_missing = options.existence == MutationExistence::kAllowMissing;
			if (options.load_document) {
				context->document =
				    opened_fd != nullptr
				        ? LoadDocumentFromFd(*opened_fd, path,
				                             {.backend = {}, .model = {}, .strict_shape = true},
				                             config.owner_uid)
				        : user_model_codec::Document(
				              UserModelListResult{.status = UserModelStatus::kNoModel});
				const auto &entries = context->document.Result();
				if (entries.status != UserModelStatus::kOk &&
				    (!allow_missing || entries.status != UserModelStatus::kNoModel)) {
					return MutationFailure(entries.status, entries.error_message);
				}
				return std::nullopt;
			}

			// No model was open (a missing model a mutation allows): there is nothing to snapshot.
			if (opened_fd == nullptr) {
				return std::nullopt;
			}
			const auto metadata = InspectOpenFile(*opened_fd);
			if (!metadata) {
				return MutationFailure(UserModelStatus::kParseError,
				                       UserModelInspectionFailedMessage(path, metadata.error()));
			}
			context->snapshot = SnapshotFromMetadata(*metadata);
			return std::nullopt;
		}

		auto CommitMutationDecision(const UserModelStoreTransaction  &transaction,
		                            const user_model_codec::Document &document,
		                            MutationDecision decision) -> UserModelMutationResult {
			switch (decision.action) {
				case MutationAction::kAbort:
					TraceTransaction<kDecided, kRefused>();
					// An abort never reports success, whatever status the decider gave it.
					if (decision.status == UserModelStatus::kOk) {
						return MutationFailure(UserModelStatus::kParseError,
						                       "Internal user model store invariant failed");
					}
					return MutationFailure(decision.status, std::move(decision.error_message));
				case MutationAction::kWrite: {
					const auto commit_result = transaction.WriteDocument(document);
					if (!AtomicFileCommitIsDurable(commit_result)) {
						return CommitFailure(commit_result, UserModelStatus::kWriteFailed,
						                     std::move(decision.failure_message),
						                     std::move(decision.sync_failed_message),
						                     std::move(decision.entry));
					}
					return UserModelMutationResult{
					    .status = UserModelStatus::kOk,
					    .entry  = std::move(decision.entry),
					};
				}
				case MutationAction::kRemove: {
					const auto commit_result = transaction.RemoveFile();
					if (!AtomicFileCommitIsDurable(commit_result)) {
						return CommitFailure(commit_result, UserModelStatus::kDeleteFailed,
						                     std::move(decision.failure_message),
						                     std::move(decision.sync_failed_message),
						                     std::move(decision.entry), true);
					}
					return UserModelMutationResult{
					    .status       = UserModelStatus::kOk,
					    .entry        = std::move(decision.entry),
					    .removed_last = true,
					};
				}
			}
			TraceTransaction<kDecided, kRefused>();
			return MutationFailure(UserModelStatus::kParseError,
			                       "Internal user model store invariant failed");
		}

	}  // namespace

	auto Mutate(const UserModelStoreConfig &config, const ModelUserName &user,
	            const MutationOptions &options, const MutationDecider &decide)
	    -> UserModelMutationResult {
		const bool allow_missing = options.existence == MutationExistence::kAllowMissing;
		auto       locked        = LockAndRevalidateForMutation(config, user, allow_missing);
		if (!locked) {
			TraceTransaction<kBegin, kRefused>();
			return std::move(locked.error());
		}

		TraceTransaction<kBegin, kGuarded>();

		MutationContext context;
		if (auto failure = PopulateMutationContext(
		        config, locked->path.Path(), ModelDescriptor(locked->opened), options, &context)) {
			TraceTransaction<kGuarded, kRefused>();
			return std::move(*failure);
		}

		const UserModelStoreTransaction transaction(std::move(*locked), config.hooks);
		auto                            decision = decide(context);
		TraceTransaction<kGuarded, kDecided>();
		return CommitMutationDecision(transaction, context.document, std::move(decision));
	}

}  // namespace howdy::native::user_model_store_internal
