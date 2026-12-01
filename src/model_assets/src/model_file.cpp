#include "model_assets/model_file.hpp"

#include "base/absolute_path.hpp"
#include "base/ascii.hpp"
#include "base/error_message.hpp"
#include "support/fd_io.hpp"
#include "support/file_metadata.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include <sys/types.h>

namespace howdy::native {
	namespace {

		enum class PlaceholderStatus : std::uint8_t {
			kOk,
			kPlaceholder,
			kReadError,
		};

		struct PlaceholderCheckResult {
			PlaceholderStatus status       = PlaceholderStatus::kOk;
			int               error_number = 0;
		};

		// Keep runtime readiness bounded to metadata checks and prefix reads. Full-file
		// SHA-256 integrity validation belongs to download-models, not FaceModel/PAM.
		auto CheckPlaceholderPrefix(const ScopedFd &file) -> PlaceholderCheckResult {
			constexpr std::size_t prefix_length = 128;
			const auto            read          = ReadFdToStringBounded({
			    .fd        = file.Get(),
			    .max_bytes = prefix_length,
			    .offset    = 0,
			});
			if (read.read_error) {
				return {.status = PlaceholderStatus::kReadError, .error_number = read.error_number};
			}
			const std::string_view prefix(read.output);
			const auto             content_start = prefix.find_first_not_of(" \t\r\n");
			const auto             content       = content_start == std::string_view::npos
			                                           ? std::string_view{}
			                                           : prefix.substr(content_start);
			if (AsciiStartsWithIgnoreCase(content, "version https://git-lfs.github.com/spec/v1") ||
			    content.starts_with('<')) {
				return {.status = PlaceholderStatus::kPlaceholder};
			}
			return {.status = PlaceholderStatus::kOk};
		}

	}  // namespace

	auto CheckOpencvModelReadiness(const AbsolutePath &model_path, const std::string_view label,
	                               const std::optional<uid_t>                   &owner_uid,
	                               const file_security_internal::ValidationRoot &validation_root)
	    -> OpenCvModelReadiness {
		// Same helper the download writer stages through, so readiness and staging accept the
		// same paths.

		const auto &path               = model_path.Path();
		const auto  directory_security = CheckSecureRootOwnedFileParent(
		    path, {.directory = kModelsDirectoryLabel, .file = label}, owner_uid, validation_root);
		if (!directory_security.ok) {
			return {
			    .status        = OpenCvModelStatus::kInsecure,
			    .error_message = directory_security.error_message,
			};
		}

		const auto named = InspectPathNoFollow(model_path);
		if (!named) {
			const int error_number = named.error();
			if (error_number == ENOENT) {
				return {
				    .status        = OpenCvModelStatus::kMissing,
				    .error_message = std::string(label) + " is missing: " + path.string(),
				};
			}
			return {
			    .status        = OpenCvModelStatus::kInsecure,
			    .error_message = "Failed to inspect " + std::string(label) + ": " + path.string() +
				                 " (" + howdy::native::SystemErrorMessage(error_number) + ")",
			};
		}
		if (const auto security = named->CheckRegularFile(path, label, owner_uid); !security.ok) {
			return {
			    .status        = OpenCvModelStatus::kInsecure,
			    .error_message = security.error_message,
			};
		}

		const auto fd = OpenReadOnlyNoFollow(model_path);
		if (!fd) {
			const int error_number = fd.error();
			return {
			    .status        = OpenCvModelStatus::kInsecure,
			    .error_message = "Failed to open " + std::string(label) + ": " + path.string() +
				                 " (" + howdy::native::SystemErrorMessage(error_number) + ")",
			};
		}
		const auto opened = InspectOpenFile(*fd);
		if (!opened) {
			const int error_number = opened.error();
			return {
			    .status        = OpenCvModelStatus::kInsecure,
			    .error_message = "Failed to fstat opened " + std::string(label) + " '" +
				                 path.string() +
				                 "': " + howdy::native::SystemErrorMessage(error_number),
			};
		}
		if (!opened->MatchesFile(*named)) {
			return {
			    .status        = OpenCvModelStatus::kInsecure,
			    .error_message = "Model file changed while opening: " + path.string(),
			};
		}
		if (const auto security = opened->CheckRegularFile(path, label, owner_uid); !security.ok) {
			return {
			    .status        = OpenCvModelStatus::kInsecure,
			    .error_message = security.error_message,
			};
		}
		if (opened->Size() == 0) {
			return {
			    .status = OpenCvModelStatus::kInvalid,
			    .error_message =
			        "Model file is empty for " + std::string(label) + ": " + path.string(),
			};
		}

		const auto placeholder = CheckPlaceholderPrefix(*fd);
		if (placeholder.status == PlaceholderStatus::kReadError) {
			return {
			    .status = OpenCvModelStatus::kInsecure,
			    .error_message =
			        "Failed to pread " + std::string(label) + " '" + path.string() +
			        "': " + howdy::native::SystemErrorMessage(placeholder.error_number),
			};
		}
		if (placeholder.status == PlaceholderStatus::kPlaceholder) {
			return {
			    .status = OpenCvModelStatus::kInvalid,
			    .error_message =
			        "Model file is a placeholder for " + std::string(label) + ": " + path.string(),
			};
		}
		return {.status = OpenCvModelStatus::kOk, .error_message = {}};
	}

}  // namespace howdy::native
