#include "base/absolute_path.hpp"
#include "base/bit_flags.hpp"
#include "base/error_message.hpp"
#include "base/path_component.hpp"
#include "base/state_trace.hpp"
#include "config/config_utils.hpp"
#include "config_file/secure_config_open.hpp"
#include "config_reader/internal.hpp"
#include "config_schema/config_limits.hpp"
#include "config_utils/config_write_states.hpp"
#include "config_validation/internal.hpp"
#include "internal.hpp"
#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"
#include "support/file_lock.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/secure_open.hpp"

#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <sys/types.h>

namespace howdy::native::config_utils_internal {

	namespace {

		constexpr auto kConfigTempPrefix = ".howdy-config-";
		constexpr auto kLockReplacedMessage =
		    "Config lock file was removed or replaced while waiting for it; retry";

	}  // namespace

	auto ConfigWriteTraceSink() noexcept -> StateTraceSink & {
		static constinit thread_local StateTraceSink sink;
		return sink;
	}

	auto AcquireConfigLock(const AbsolutePath                           &config_path,
	                       const file_security_internal::ValidationRoot &validation_root)
	    -> std::expected<ValidatedLock, std::string> {
		const auto fail = [](std::string_view reason) -> std::unexpected<std::string> {
			return std::unexpected(std::string(kConfigFileLockFailureMessage) + ": " +
			                       std::string(reason));
		};
		const auto lock_path = LockFilePath(config_path.Path());
		const auto parent    = AbsolutePath::Parse(lock_path.parent_path().native());
		const auto leaf      = PathComponent::Parse(lock_path.filename().native());
		if (!parent || !leaf) {
			return fail("invalid config lock path");
		}
		const auto owner     = DefaultSecureOwnerUid();
		const auto directory = OpenValidatedDirectory(*parent, {.owner = owner}, validation_root);
		if (!directory) {
			return fail(DescribeSecureOpenError(directory.error(), "Config lock directory",
			                                    parent->Path(), owner.value_or(0)));
		}
		constexpr mode_t owner_only_forbidden = 0077;
		auto lock = AcquireValidatedLock(*directory, *leaf,
		                                 {.owner = owner, .forbidden_mode = owner_only_forbidden});
		if (lock) {
			return std::move(*lock);
		}
		const auto error = lock.error();
		using enum SecureOpenErrorKind;
		if (error.kind == kUnlinked || error.kind == kPathReplaced) {
			return fail(kLockReplacedMessage);
		}
		if (error.kind == kForbiddenMode) {
			// A reader can also take flock. Changing permissions cannot revoke an open fd.
			return fail(std::format("Config lock file must not be accessible by group or others "
			                        "(mode {:04o}, expected 0600; remove {} while no howdy config "
			                        "write is running)",
			                        MaskedBits(error.rejected_mode, 07777U), lock_path.string()));
		}
		if (error.kind == kSystem) {
			return fail(SystemErrorMessageWithNumber(error.error_number));
		}
		return fail(
		    DescribeSecureOpenError(error, "Config lock file", lock_path, owner.value_or(0)));
	}

	auto CheckExpectedContent(const AbsolutePath &config_path, const std::string &expected,
	                          const file_security_internal::ValidationRoot &validation_root)
	    -> ConfigWriteResult {
		auto opened =
		    OpenSecureConfigForRead(config_path, DefaultSecureOwnerUid(), validation_root);
		if (!opened) {
			return ConfigOpenFailure(std::move(opened.error()));
		}
		const auto current_content = ReadConfigFromFd(opened->Descriptor());
		if (!current_content.has_value()) {
			return {
			    .status  = ConfigWriteStatus::kReadFailed,
			    .message = kConfigFileReadFailureMessage,
			};
		}
		if (*current_content != expected) {
			return {
			    .status  = ConfigWriteStatus::kStale,
			    .message = kStaleEditedConfigMessage,
			};
		}
		return {.status = ConfigWriteStatus::kOk};
	}

	auto InstallConfigContent(const AbsolutePath &config_path, const std::string &content,
	                          SyncParentDirectoryFn sync_parent)
	    -> std::optional<AtomicFileCommitResult> {
		auto staged = PrepareStagedFile(
		    config_path.Path(), kConfigTempPrefix, kDefaultAtomicFileMode,
		    StagedFileMetadataPolicy::kPreserveExisting, StagedFileParentPolicy::kRequireExisting);
		if (!staged.has_value()) {
			TraceConfigWrite<kReadyToStage, kRefused>();
			return std::nullopt;
		}
		TraceConfigWrite<kReadyToStage, kStaged>();
		if (!WriteAllToFd(staged->Fd().Get(), content)) {
			staged->Cleanup();
			TraceConfigWrite<kStaged, kAborted>();
			return AtomicFileCommitResult::kNotCommitted;
		}

		TraceConfigWrite<kStaged, kWritten>();
		const auto result = InstallStagedFile(*staged, config_path.Path(), sync_parent);
		if (AtomicFileCommitIsDurable(result)) {
			TraceConfigWrite<kWritten, kDurable>();
		} else if (AtomicFileMayHaveCommitted(result)) {
			TraceConfigWrite<kWritten, kDurabilityUncertain>();
		} else {
			TraceConfigWrite<kWritten, kAborted>();
		}
		return result;
	}

}  // namespace howdy::native::config_utils_internal

namespace howdy::native {

	auto ValidateConfigContent(const std::string &content) -> ConfigValidationResult {
		if (content.size() > kMaxConfigFileSize) {
			return {
			    .status  = ConfigValidationStatus::kTooLarge,
			    .message = config_utils_internal::kUpdatedConfigTooLargeMessage,
			};
		}

		ConfigReader const config(content);
		if (config.Damage() != ConfigDamage::kNone) {
			return {
			    .status  = ConfigValidationStatus::kDamaged,
			    .message = std::format("Config {}", ConfigDamageDescription(config.Damage())),
			};
		}
		if (!config.Ok()) {
			return {
			    .status  = ConfigValidationStatus::kUnparsable,
			    .message = config_utils_internal::kUpdatedConfigInvalidMessage,
			};
		}

		if (auto invalid_setting = ValidateRuntimeConfig(config)) {
			return {
			    .status  = ConfigValidationStatus::kInvalidSetting,
			    .message = std::move(*invalid_setting),
			};
		}

		return {.status = ConfigValidationStatus::kOk};
	}

}  // namespace howdy::native
