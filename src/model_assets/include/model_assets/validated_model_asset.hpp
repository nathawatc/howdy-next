#pragma once

#include "base/absolute_path.hpp"
#include "model_assets/model_file.hpp"
#include "model_assets/opencv_model_manifest.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/secure_open.hpp"
#include "support/trust_policy.hpp"

#include <expected>
#include <utility>
#include <vector>

namespace howdy::native {

	class ValidatedModelAsset;

	// Opens a pinned model file from a validated directory FD, checks owner, mode, regular-file
	// type, link count, and exact manifest byte size, and reads the bytes from that same FD.
	// Full-file SHA-256 verification belongs in download-models, not runtime model loading.
	[[nodiscard]] auto LoadValidatedModelAsset(const ValidatedDirFd        &directory,
	                                           const OpenCvModelDescriptor &descriptor,
	                                           const TrustPolicy           &policy)
	    -> std::expected<ValidatedModelAsset, OpenCvModelReadiness>;

	class ValidatedModelAsset final {
	public:
		[[nodiscard]] auto Bytes() const noexcept -> const std::vector<unsigned char> & {
			return bytes_;
		}

	private:
		friend auto LoadValidatedModelAsset(const ValidatedDirFd        &directory,
		                                    const OpenCvModelDescriptor &descriptor,
		                                    const TrustPolicy           &policy)
		    -> std::expected<ValidatedModelAsset, OpenCvModelReadiness>;

		explicit ValidatedModelAsset(std::vector<unsigned char> bytes)
		    : bytes_(std::move(bytes)) {}

		std::vector<unsigned char> bytes_;
	};

	class ValidatedModelAssetSet;

	[[nodiscard]] auto LoadValidatedModelAssets(const ValidatedDirFd &directory,
	                                            const TrustPolicy    &policy)
	    -> std::expected<ValidatedModelAssetSet, OpenCvModelReadiness>;

	// The pair always loads the pinned YuNet and SFace filenames from a validated directory/FD
	// after owner, permission, regular-file, link-count, and exact manifest size checks.
	class ValidatedModelAssetSet final {
	public:
		[[nodiscard]] auto Detector() const noexcept -> const ValidatedModelAsset & {
			return detector_;
		}

		[[nodiscard]] auto Recognizer() const noexcept -> const ValidatedModelAsset & {
			return recognizer_;
		}

	private:
		friend auto LoadValidatedModelAssets(const ValidatedDirFd &directory,
		                                     const TrustPolicy    &policy)
		    -> std::expected<ValidatedModelAssetSet, OpenCvModelReadiness>;

		struct Pair {
			ValidatedModelAsset detector;
			ValidatedModelAsset recognizer;
		};

		explicit ValidatedModelAssetSet(Pair pair)
		    : detector_(std::move(pair.detector))
		    , recognizer_(std::move(pair.recognizer)) {}

		ValidatedModelAsset detector_;
		ValidatedModelAsset recognizer_;
	};

	[[nodiscard]] auto
	LoadValidatedModelAssets(const AbsolutePath &directory, const TrustPolicy &policy,
	                         const file_security_internal::ValidationRoot &root = {})
	    -> std::expected<ValidatedModelAssetSet, OpenCvModelReadiness>;

}  // namespace howdy::native
