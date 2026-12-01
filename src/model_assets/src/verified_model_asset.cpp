#include "model_assets/verified_model_asset.hpp"

#include "base/absolute_path.hpp"
#include "base/error_message.hpp"
#include "base/path_component.hpp"
#include "model_assets/model_file.hpp"
#include "model_assets/opencv_model_manifest.hpp"
#include "support/fd_io.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/secure_open.hpp"
#include "support/trust_policy.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <expected>
#include <format>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openssl/evp.h>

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

		auto MatchesSha256(std::string_view data, std::string_view expected) -> bool {
			std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
			unsigned int                               length      = 0;
			constexpr std::size_t                      sha256_size = 32;
			if (expected.size() != sha256_size * 2 ||
			    EVP_Digest(data.data(), data.size(), digest.data(), &length, EVP_sha256(),
			               nullptr) != 1 ||
			    length != sha256_size) {
				return false;
			}

			std::string hex;
			hex.reserve(expected.size());
			for (const unsigned char byte : std::span(digest).first(sha256_size)) {
				std::format_to(std::back_inserter(hex), "{:02x}", byte);
			}
			return hex == expected;
		}

	}  // namespace

	auto LoadVerifiedModelAsset(const ValidatedDirFd        &directory,
	                            const OpenCvModelDescriptor &descriptor, const TrustPolicy &policy)
	    -> std::expected<VerifiedModelAsset, OpenCvModelReadiness> {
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
			const auto detail = error.error_number != 0 ? SystemErrorMessage(error.error_number)
			                                            : "file failed its trust checks";
			return Rejected(OpenCvModelStatus::kInsecure, descriptor.filename, detail);
		}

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
		if (read.output.size() != size || !MatchesSha256(read.output, descriptor.sha256)) {
			return Rejected(OpenCvModelStatus::kInvalid, descriptor.filename,
			                "model size or SHA-256 does not match the manifest");
		}
		return VerifiedModelAsset(
		    std::vector<unsigned char>(read.output.begin(), read.output.end()));
	}

	auto LoadVerifiedModelAssets(const ValidatedDirFd &directory, const TrustPolicy &policy)
	    -> std::expected<VerifiedModelAssetSet, OpenCvModelReadiness> {
		auto detector = LoadVerifiedModelAsset(directory, kYunetModelDescriptor, policy);
		if (!detector) {
			return std::unexpected(std::move(detector.error()));
		}
		auto recognizer = LoadVerifiedModelAsset(directory, kSfaceModelDescriptor, policy);
		if (!recognizer) {
			return std::unexpected(std::move(recognizer.error()));
		}
		return VerifiedModelAssetSet({
		    .detector   = std::move(*detector),
		    .recognizer = std::move(*recognizer),
		});
	}

	auto LoadVerifiedModelAssets(const AbsolutePath &directory, const TrustPolicy &policy,
	                             const file_security_internal::ValidationRoot &root)
	    -> std::expected<VerifiedModelAssetSet, OpenCvModelReadiness> {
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
		return LoadVerifiedModelAssets(*opened, policy);
	}

}  // namespace howdy::native
