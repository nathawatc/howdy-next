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

	class VerifiedModelAsset;

	[[nodiscard]] auto LoadVerifiedModelAsset(const ValidatedDirFd        &directory,
	                                          const OpenCvModelDescriptor &descriptor,
	                                          const TrustPolicy           &policy)
	    -> std::expected<VerifiedModelAsset, OpenCvModelReadiness>;

	class VerifiedModelAsset final {
	public:
		[[nodiscard]] auto Bytes() const noexcept -> const std::vector<unsigned char> & {
			return bytes_;
		}

	private:
		friend auto LoadVerifiedModelAsset(const ValidatedDirFd        &directory,
		                                   const OpenCvModelDescriptor &descriptor,
		                                   const TrustPolicy           &policy)
		    -> std::expected<VerifiedModelAsset, OpenCvModelReadiness>;

		explicit VerifiedModelAsset(std::vector<unsigned char> bytes)
		    : bytes_(std::move(bytes)) {}

		std::vector<unsigned char> bytes_;
	};

	class VerifiedModelAssetSet;

	[[nodiscard]] auto LoadVerifiedModelAssets(const ValidatedDirFd &directory,
	                                           const TrustPolicy    &policy)
	    -> std::expected<VerifiedModelAssetSet, OpenCvModelReadiness>;

	// The pair always uses the pinned YuNet and SFace models. The engine sees only checked bytes.
	class VerifiedModelAssetSet final {
	public:
		[[nodiscard]] auto Detector() const noexcept -> const VerifiedModelAsset & {
			return detector_;
		}

		[[nodiscard]] auto Recognizer() const noexcept -> const VerifiedModelAsset & {
			return recognizer_;
		}

	private:
		friend auto LoadVerifiedModelAssets(const ValidatedDirFd &directory,
		                                    const TrustPolicy    &policy)
		    -> std::expected<VerifiedModelAssetSet, OpenCvModelReadiness>;

		struct Pair {
			VerifiedModelAsset detector;
			VerifiedModelAsset recognizer;
		};

		explicit VerifiedModelAssetSet(Pair pair)
		    : detector_(std::move(pair.detector))
		    , recognizer_(std::move(pair.recognizer)) {}

		VerifiedModelAsset detector_;
		VerifiedModelAsset recognizer_;
	};

	[[nodiscard]] auto
	LoadVerifiedModelAssets(const AbsolutePath &directory, const TrustPolicy &policy,
	                        const file_security_internal::ValidationRoot &root = {})
	    -> std::expected<VerifiedModelAssetSet, OpenCvModelReadiness>;

}  // namespace howdy::native
