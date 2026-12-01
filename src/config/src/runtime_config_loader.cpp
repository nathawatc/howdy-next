#include "config/runtime_config_loader.hpp"

#include "base/error_message.hpp"
#include "base/face_metric.hpp"
#include "config/config_utils.hpp"
#include "config_file/secure_config_open.hpp"
#include "config_reader/internal.hpp"
#include "config_schema/config_schema.hpp"
#include "config_schema/runtime_config.hpp"
#include "config_validation/internal.hpp"
#include "runtime_config_loader/internal.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"

#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <utility>

#include <sys/types.h>

namespace howdy::native {

	namespace {

		template <RuntimeConfigLoadStatus status>
		auto FailureResult(const std::filesystem::path &path, std::string error_message,
		                   int error_code = 0) -> RuntimeConfigLoadResult {
			static_assert(status != RuntimeConfigLoadStatus::kOk);
			return RuntimeConfigLoadResult{
			    .ok            = false,
			    .status        = status,
			    .path          = path,
			    .error_message = std::move(error_message),
			    .error_code    = error_code,
			};
		}

		auto SuccessResult(const std::filesystem::path &path, RuntimeConfig config)
		    -> RuntimeConfigLoadResult {
			return RuntimeConfigLoadResult{
			    .ok     = true,
			    .status = RuntimeConfigLoadStatus::kOk,
			    .path   = path,
			    .config = std::move(config),
			};
		}

		auto ReadCoreConfig(const ConfigReader &reader) -> CoreConfig {
			using enum config_schema::OptionId;
			return {
			    .detection_notice    = ReadRuntimeBool(reader, kCoreDetectionNotice),
			    .no_confirmation     = ReadRuntimeBool(reader, kCoreNoConfirmation),
			    .abort_if_ssh        = ReadRuntimeBool(reader, kCoreAbortIfSsh),
			    .abort_if_lid_closed = ReadRuntimeBool(reader, kCoreAbortIfLidClosed),
			    .disabled            = ReadRuntimeBool(reader, kCoreDisabled),
			};
		}

		auto ReadVideoConfig(const ConfigReader &reader) -> VideoConfig {
			using enum config_schema::OptionId;
			return {
			    .timeout              = ReadRuntimeInt(reader, kVideoTimeout),
			    .device_path          = ReadRuntimeString(reader, kVideoDevicePath),
			    .warn_no_device       = ReadRuntimeBool(reader, kVideoWarnNoDevice),
			    .max_height           = ReadRuntimeFloat(reader, kVideoMaxHeight),
			    .frame_width          = ReadRuntimeInt(reader, kVideoFrameWidth),
			    .frame_height         = ReadRuntimeInt(reader, kVideoFrameHeight),
			    .clahe_enabled        = ReadRuntimeBool(reader, kVideoClaheEnabled),
			    .clahe_clip_limit     = ReadRuntimeFloat(reader, kVideoClaheClipLimit),
			    .clahe_tile_grid_size = ReadRuntimeInt(reader, kVideoClaheTileGridSize),
			    .dark_threshold       = ReadRuntimeFloat(reader, kVideoDarkThreshold),
			    .force_mjpeg          = ReadRuntimeBool(reader, kVideoForceMjpeg),
			    .exposure             = ReadRuntimeInt(reader, kVideoExposure),
			    .device_fps           = ReadRuntimeInt(reader, kVideoDeviceFps),
			    .rotate               = ReadRuntimeInt(reader, kVideoRotate),
			};
		}

		auto ReadFaceConfig(const ConfigReader &reader, FaceMetric metric) -> FaceConfig {
			using enum config_schema::OptionId;
			FaceConfig config{
			    .yunet_score_threshold = ReadRuntimeFloat(reader, kFaceYunetScoreThreshold),
			    .yunet_nms_threshold   = ReadRuntimeFloat(reader, kFaceYunetNmsThreshold),
			    .yunet_top_k           = ReadRuntimeInt(reader, kFaceYunetTopK),
			    .sface_metric          = metric,
			};
			config.sface_threshold = ReadSfaceThreshold(reader, metric);
			return config;
		}

		auto ReadDebugConfig(const ConfigReader &reader) -> DebugConfig {
			return {
			    .end_report = ReadRuntimeBool(reader, config_schema::OptionId::kDebugEndReport),
			};
		}

		auto PopulateRuntimeConfig(const ConfigReader &reader) -> std::optional<RuntimeConfig> {
			const auto metric = ReadSfaceMetric(reader);
			if (!metric.has_value()) {
				return std::nullopt;
			}

			RuntimeConfig config;
			config.core  = ReadCoreConfig(reader);
			config.video = ReadVideoConfig(reader);
			config.face  = ReadFaceConfig(reader, *metric);
			config.debug = ReadDebugConfig(reader);
			return config;
		}

		// Reads, parses, validates and populates from a descriptor whose security checks have
		// already passed; `config_path` only names the source in results and messages.
		auto LoadCheckedRuntimeConfig(int fd, const std::filesystem::path &config_path)
		    -> RuntimeConfigLoadResult {
			const auto content = ReadConfigFromFd(fd);
			if (!content.has_value()) {
				return FailureResult<RuntimeConfigLoadStatus::kParseError>(
				    config_path, "Failed to parse config: " + config_path.string() + " (error -1)");
			}

			const ConfigReader reader(*content);
			if (reader.Damage() != ConfigDamage::kNone) {
				return FailureResult<RuntimeConfigLoadStatus::kParseError>(
				    config_path,
				    std::format("{} {}: {}; repair it with \"howdy config\"", kConfigFileLabel,
					            ConfigDamageDescription(reader.Damage()), config_path.string()));
			}
			if (!reader.Ok()) {
				return FailureResult<RuntimeConfigLoadStatus::kParseError>(
				    config_path, "Failed to parse config: " + config_path.string() + " (error " +
				                     std::to_string(reader.ParseError()) + ")");
			}

			if (const auto validation = ValidateRuntimeConfig(reader)) {
				return FailureResult<RuntimeConfigLoadStatus::kInvalidRuntimeValue>(
				    config_path,
				    "Invalid runtime config in " + config_path.string() + ": " + *validation);
			}

			auto populated = PopulateRuntimeConfig(reader);
			if (!populated.has_value()) {
				return FailureResult<RuntimeConfigLoadStatus::kInvalidRuntimeValue>(
				    config_path,
				    "Invalid runtime config in " + config_path.string() + ": unknown face metric");
			}
			return SuccessResult(config_path, std::move(*populated));
		}

	}  // namespace

	auto LoadRuntimeConfig(const std::filesystem::path                  &config_path,
	                       const std::optional<uid_t>                    owner_uid,
	                       const file_security_internal::ValidationRoot &validation_root)
	    -> RuntimeConfigLoadResult {
		const auto opened = OpenSecureConfigForRead(config_path, owner_uid, validation_root);
		if (!opened.fd.Valid()) {
			return FailureResult<RuntimeConfigLoadStatus::kPathError>(
			    config_path,
			    "Failed to inspect Config file: " + config_path.string() + " (" +
			        howdy::native::SystemErrorMessage(opened.open_error) + ")" +
			        ConfigAccessErrorHint(opened.open_error),
			    opened.open_error);
		}
		if (!opened.security.ok) {
			return FailureResult<RuntimeConfigLoadStatus::kPathError>(
			    config_path, opened.security.error_message, opened.security.error_code);
		}
		return LoadCheckedRuntimeConfig(opened.fd.Get(), config_path);
	}

	auto LoadRuntimeConfigFromFd(int config_fd, const std::filesystem::path &display_path,
	                             uid_t owner_uid) -> RuntimeConfigLoadResult {
		// The descriptor was opened elsewhere, so there are no directories to walk: the opener
		// checked them, and an open descriptor keeps naming the inode it was opened on.
		const auto read_only = CheckReadOnlyFd(config_fd, display_path, kConfigFileLabel);
		if (!read_only.ok) {
			return FailureResult<RuntimeConfigLoadStatus::kPathError>(
			    display_path, read_only.error_message, read_only.error_code);
		}
		const auto security =
		    CheckSecureRootOwnedFd(config_fd, display_path, kConfigFileLabel, owner_uid);
		if (!security.ok) {
			return FailureResult<RuntimeConfigLoadStatus::kPathError>(
			    display_path, security.error_message, security.error_code);
		}
		return LoadCheckedRuntimeConfig(config_fd, display_path);
	}
}  // namespace howdy::native
