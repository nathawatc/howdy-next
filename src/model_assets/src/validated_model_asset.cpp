#include "model_assets/validated_model_asset.hpp"

#include "base/absolute_path.hpp"
#include "base/error_message.hpp"
#include "base/path_component.hpp"
#include "model_assets/model_file.hpp"
#include "model_assets/opencv_model_manifest.hpp"
#include "support/fd_io.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/secure_open.hpp"
#include "support/trust_policy.hpp"

#include <cerrno>
#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace howdy::native {

	namespace {

		constexpr std::size_t kMaxOpencvModelBytes = std::size_t{64} * 1024U * 1024U;

		auto Rejected(OpenCvModelStatus status, std::string_view filename, std::string reason)
		    -> std::unexpected<OpenCvModelReadiness> {
			return std::unexpected(OpenCvModelReadiness{
			    .status        = status,
			    .error_message = std::string(filename) + ": " + std::move(reason),
			});
		}

	}  // namespace

	auto LoadValidatedModelAsset(const ValidatedDirFd        &directory,
	                             const OpenCvModelDescriptor &descriptor, const TrustPolicy &policy)
	    -> std::expected<ValidatedModelAsset, OpenCvModelReadiness> {
		const auto name = PathComponent::Parse(descriptor.filename);
		if (!name || descriptor.size == 0 || descriptor.size > kMaxOpencvModelBytes) {
			return Rejected(OpenCvModelStatus::kInvalid, descriptor.filename,
			                "invalid model manifest entry");
		}

		const auto file = OpenValidatedFile<ValidatedAccess::kReadOnly>(directory, *name, policy);
		if (!file) {
			const auto error = file.error();
			if (error.error_number == ENOENT) {
				return Rejected(OpenCvModelStatus::kMissing, descriptor.filename,
				                "model is missing");
			}
			if (error.kind == SecureOpenErrorKind::kEmptyFile) {
				return Rejected(OpenCvModelStatus::kInvalid, descriptor.filename,
				                "model file is empty");
			}
			const auto detail = error.error_number != 0 ? SystemErrorMessage(error.error_number)
			                                            : "file failed its trust checks";
			return Rejected(OpenCvModelStatus::kInsecure, descriptor.filename, detail);
		}

		// Read bytes directly from the validated FD and enforce the pinned manifest size.
		// Full-file SHA-256 verification belongs in download-models (INV-MODEL-001).
		const auto size = static_cast<std::size_t>(descriptor.size);
		const auto read = ReadFdToStringBounded({
		    .fd            = file->Get(),
		    .max_bytes     = size + 1,
		    .reserve_bytes = size,
		    .offset        = 0,
		});
		if (read.read_error) {
			return Rejected(OpenCvModelStatus::kInsecure, descriptor.filename,
			                SystemErrorMessage(read.error_number));
		}
		if (read.output.size() != size) {
			return Rejected(OpenCvModelStatus::kInvalid, descriptor.filename,
			                "model size does not match the manifest");
		}
		return ValidatedModelAsset(
		    std::vector<unsigned char>(read.output.begin(), read.output.end()));
	}

	auto LoadValidatedModelAssets(const ValidatedDirFd &directory, const TrustPolicy &policy)
	    -> std::expected<ValidatedModelAssetSet, OpenCvModelReadiness> {
		auto detector = LoadValidatedModelAsset(directory, kYunetModelDescriptor, policy);
		if (!detector) {
			return std::unexpected(std::move(detector.error()));
		}
		auto recognizer = LoadValidatedModelAsset(directory, kSfaceModelDescriptor, policy);
		if (!recognizer) {
			return std::unexpected(std::move(recognizer.error()));
		}
		return ValidatedModelAssetSet({
		    .detector   = std::move(*detector),
		    .recognizer = std::move(*recognizer),
		});
	}

	auto LoadValidatedModelAssets(const AbsolutePath &directory, const TrustPolicy &policy,
	                              const file_security_internal::ValidationRoot &root)
	    -> std::expected<ValidatedModelAssetSet, OpenCvModelReadiness> {
		const auto opened = OpenValidatedDirectory(directory, policy, root);
		if (!opened) {
			const auto error = opened.error();
			if (error.error_number == ENOENT) {
				return Rejected(OpenCvModelStatus::kMissing, kModelsDirectoryLabel,
				                "directory is missing");
			}
			return Rejected(OpenCvModelStatus::kInsecure, kModelsDirectoryLabel,
			                error.error_number != 0 ? SystemErrorMessage(error.error_number)
			                                        : "directory failed its trust checks");
		}
		return LoadValidatedModelAssets(*opened, policy);
	}

}  // namespace howdy::native
