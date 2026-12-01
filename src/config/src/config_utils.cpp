#include "config/config_utils.hpp"

#include "config_file/secure_config_open.hpp"
#include "config_reader/internal.hpp"
#include "config_schema/config_limits.hpp"
#include "config_schema/config_schema.hpp"
#include "config_utils/config_write_states.hpp"
#include "config_utils/internal.hpp"
#include "support/atomic_files.hpp"
#include "support/file_lock.hpp"
#include "support/file_security.hpp"
#include "support/scoped_fd.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <utility>

namespace howdy::native {

	namespace {

		auto Failure(ConfigWriteStatus status, std::string message) -> ConfigWriteResult {
			return {.status = status, .message = std::move(message)};
		}

		// The fallback for read-backs: no value holds a newline, so a key that is missing never
		// passes for one that reads back, not even for an empty value.
		constexpr auto kMissingValue = "\n";

		// Without a config around it, only the value can be to blame: inih cuts an overlong line at
		// a limit its build sets.
		auto ValueReadsBack(const config_schema::Option &option, const std::string &value) -> bool {
			const auto section = std::string(option.section);
			const auto key     = std::string(option.key);
			return ConfigReader(std::format("[{}]\n{} = {}\n", section, key, value))
			           .Get(section, key, kMissingValue) == value;
		}

	}  // namespace

	auto ReplaceConfigContentAtomically(const std::filesystem::path &config_path,
	                                    const std::string           &content,
	                                    const ConfigReplaceOptions  &options) -> ConfigWriteResult {
		using config_utils_internal::TraceConfigWrite;
		using enum config_utils_internal::ConfigWriteState;

		if (content.size() > kMaxConfigFileSize) {
			TraceConfigWrite<kBegin, kRefused>();
			return Failure(ConfigWriteStatus::kInvalidConfig,
			               config_utils_internal::kUpdatedConfigTooLargeMessage);
		}
		if (const auto damage = FindConfigDamage(content); damage != ConfigDamage::kNone) {
			TraceConfigWrite<kBegin, kRefused>();
			return Failure(ConfigWriteStatus::kInvalidConfig,
			               std::format("Config {}", ConfigDamageDescription(damage)));
		}

		auto initial_security =
		    CheckSecureConfigPath(config_path, DefaultSecureOwnerUid(), options.validation_root);
		if (!initial_security.ok) {
			TraceConfigWrite<kBegin, kRefused>();
			return config_utils_internal::PathFailure(std::move(initial_security));
		}

		TraceConfigWrite<kBegin, kPathChecked>();

		ScopedFileLock config_lock;
		if (options.lock) {
			auto acquired = config_utils_internal::AcquireConfigLock(config_path);
			if (!acquired.has_value()) {
				TraceConfigWrite<kPathChecked, kRefused>();
				return Failure(ConfigWriteStatus::kLockFailed, std::move(acquired.error()));
			}
			config_lock = std::move(*acquired);
		}

		TraceConfigWrite<kPathChecked, kWriteGuarded>();

		if (options.validate_runtime) {
			if (auto validation = ValidateConfigContent(content);
			    validation.status != ConfigValidationStatus::kOk) {
				TraceConfigWrite<kWriteGuarded, kRefused>();
				return Failure(ConfigWriteStatus::kInvalidConfig, std::move(validation.message));
			}
		}

		auto final_security =
		    CheckSecureConfigPath(config_path, DefaultSecureOwnerUid(), options.validation_root);
		if (!final_security.ok) {
			TraceConfigWrite<kWriteGuarded, kRefused>();
			return config_utils_internal::PathFailure(std::move(final_security));
		}

		if (options.expected_current_content != nullptr) {
			auto expected = config_utils_internal::CheckExpectedContent(
			    config_path, *options.expected_current_content, options.validation_root);
			if (expected.status != ConfigWriteStatus::kOk) {
				TraceConfigWrite<kWriteGuarded, kRefused>();
				return expected;
			}
		}
		TraceConfigWrite<kWriteGuarded, kReadyToStage>();
		const auto install_result =
		    config_utils_internal::InstallConfigContent(config_path, content, options.sync_parent);
		if (!install_result.has_value()) {
			return Failure(ConfigWriteStatus::kStagingFailed, "Failed to stage updated config");
		}
		if (*install_result == AtomicFileCommitResult::kCommittedSyncFailed) {
			return Failure(ConfigWriteStatus::kDurabilityUncertain,
			               "Config was installed, but its directory could not be synced; verify "
			               "state before retrying");
		}
		if (!AtomicFileCommitIsDurable(*install_result)) {
			return Failure(ConfigWriteStatus::kInstallFailed, kEditedConfigInstallFailedMessage);
		}
		return {.status = ConfigWriteStatus::kOk};
	}

	auto UpdateConfigValue(const std::filesystem::path &config_path,
	                       const ConfigValueUpdate &update, const ConfigUpdateOptions &options)
	    -> ConfigWriteResult {
		if (!config_utils_internal::IsSafeIniScalarValue(update.value)) {
			return Failure(ConfigWriteStatus::kInvalidRequest,
			               "Config values must be single-line scalars and cannot start with [");
		}
		// The request alone decides these, so they come before the config is touched.
		const auto not_found = [&update] -> ConfigWriteResult {
			return Failure(ConfigWriteStatus::kInvalidRequest,
			               "Could not find a \"" + update.key + "\" config option to set");
		};
		const auto schema = config_schema::RuntimeConfigOptions();
		const auto option = std::ranges::find_if(schema, [&](const auto &candidate) -> auto {
			return candidate.key == update.key;
		});
		if (option == schema.end()) {
			return not_found();
		}
		if (!config_utils_internal::ReadsBackUnchanged(update.value)) {
			return Failure(ConfigWriteStatus::kInvalidRequest,
			               "Config values cannot start or end with whitespace, start with ;, or "
			               "contain an inline comment (whitespace followed by ;)");
		}
		if (!ValueReadsBack(*option, update.value)) {
			return Failure(ConfigWriteStatus::kInvalidRequest,
			               "Config value cannot be read back as given; it may be too long");
		}
		auto initial_security =
		    CheckSecureConfigPath(config_path, DefaultSecureOwnerUid(), options.validation_root);
		if (!initial_security.ok) {
			return config_utils_internal::PathFailure(std::move(initial_security));
		}

		ScopedFileLock config_lock;
		if (options.lock) {
			auto acquired = config_utils_internal::AcquireConfigLock(config_path);
			if (!acquired.has_value()) {
				return Failure(ConfigWriteStatus::kLockFailed, std::move(acquired.error()));
			}
			config_lock = std::move(*acquired);
		}

		auto opened =
		    OpenSecureConfigForRead(config_path, DefaultSecureOwnerUid(), options.validation_root);
		if (!opened.fd.Valid()) {
			return config_utils_internal::OpenFailure(opened.open_error);
		}
		if (!opened.security.ok) {
			return config_utils_internal::PathFailure(std::move(opened.security));
		}

		const auto current_content = ReadConfigFromFd(opened.fd.Get());
		opened.fd.Reset();
		if (!current_content.has_value()) {
			return Failure(ConfigWriteStatus::kReadFailed,
			               config_utils_internal::kConfigFileReadFailureMessage);
		}
		// Before the edit, which reads lines as inih does only in an undamaged config.
		if (const auto damage = FindConfigDamage(*current_content); damage != ConfigDamage::kNone) {
			return Failure(ConfigWriteStatus::kInvalidConfig,
			               std::format("{} {}; repair it with \"howdy config\"", kConfigFileLabel,
			                           ConfigDamageDescription(damage)));
		}
		auto lines = config_utils_internal::SplitLinesPreserveNewlines(*current_content);

		const auto replaced = config_utils_internal::ReplaceLineValue(
		    lines, {.section = option->section, .key = update.key, .value = update.value});
		switch (replaced.result) {
			case config_utils_internal::ConfigLineReplaceResult::kReplaced:
				break;
			case config_utils_internal::ConfigLineReplaceResult::kNotFound:
				return not_found();
			// Both are problems of the current config, not of the request.
			case config_utils_internal::ConfigLineReplaceResult::kDuplicate:
				return Failure(ConfigWriteStatus::kInvalidConfig,
				               "Config option \"" + update.key +
				                   "\" appears more than once in section [" +
				                   std::string(option->section) + "]");
			case config_utils_internal::ConfigLineReplaceResult::kAmbiguousContinuation:
				return Failure(ConfigWriteStatus::kInvalidConfig,
				               "Config line " + std::to_string(replaced.line) +
				                   " is indented, so updating \"" + update.key +
				                   "\" could drop it or change what it belongs to; edit that line, "
				                   "then retry");
		}

		const auto updated_content = config_utils_internal::JoinLines(lines);
		if (ConfigReader(updated_content)
		        .Get(std::string(option->section), update.key, kMissingValue) != update.value) {
			return Failure(ConfigWriteStatus::kInvalidConfig,
			               config_utils_internal::kUpdatedConfigInvalidMessage);
		}
		if (options.validate_runtime) {
			if (auto validation = ValidateConfigContent(updated_content);
			    validation.status != ConfigValidationStatus::kOk) {
				// A config that was valid before the update fails because of the requested value.
				const bool request_at_fault =
				    ValidateConfigContent(*current_content).status == ConfigValidationStatus::kOk;
				return Failure(request_at_fault ? ConfigWriteStatus::kInvalidRequest
				                                : ConfigWriteStatus::kInvalidConfig,
				               std::move(validation.message));
			}
		}

		// The lock above is still held, and the content was validated above.
		auto result =
		    ReplaceConfigContentAtomically(config_path, updated_content,
			                               {
		                                       .lock                     = false,
		                                       .validate_runtime         = false,
		                                       .expected_current_content = &*current_content,
		                                       .validation_root          = options.validation_root,
		                                   });
		if (result.status == ConfigWriteStatus::kInstallFailed) {
			result.message = "Failed to update config file";
		}
		if (result.status == ConfigWriteStatus::kStale) {
			result.message = "Config changed during the update; retry";
		}
		return result;
	}

}  // namespace howdy::native
