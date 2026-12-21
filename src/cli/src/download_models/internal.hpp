#pragma once

#include "base/absolute_path.hpp"
#include "command_catalog/command_invocation.hpp"
#include "model_assets/opencv_model_manifest.hpp"
#include "support/atomic_files.hpp"
#include "support/file_metadata.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/scoped_fd.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

#include <sys/types.h>

#include <curl/curl.h>

namespace howdy::native::download_models_internal {

	// curl_easy_setopt(3) requires long for this option family across the C vararg boundary.
	using CurlLong = decltype(0L);

	using StagedDownloadFile                       = StagedFile;
	inline constexpr std::size_t kMaxDownloadBytes = std::size_t{100} * 1024 * 1024;

	struct DownloadWriteContext {
		StagedDownloadFile *staged        = nullptr;
		std::size_t         bytes_written = 0;
		std::size_t         max_bytes     = kMaxDownloadBytes;
	};

	using DownloadFileFn      = bool (*)(const std::string &url, StagedDownloadFile &staged);
	using ModelFileOwnerUidFn = std::optional<uid_t> (*)();
	using Sha256FileFn        = std::optional<std::string> (*)(const ScopedFd &file);
	using InspectFileFn       = std::expected<FileMetadata, int> (*)(const ScopedFd &file);

	struct CurlSetoptOperations {
		void *context = nullptr;

		CURLcode (*set_long)(void *context, CURL *curl, CURLoption option,
		                     CurlLong value)      = nullptr;
		CURLcode (*set_off_t)(void *context, CURL *curl, CURLoption option,
		                      curl_off_t value)   = nullptr;
		CURLcode (*set_string)(void *context, CURL *curl, CURLoption option,
		                       const char *value) = nullptr;
	};

	[[nodiscard]] auto DownloadFile(const std::string &url, StagedDownloadFile &staged) -> bool;
	[[nodiscard]] auto Sha256FileDescriptor(const ScopedFd &file) -> std::optional<std::string>;
	[[nodiscard]] auto ConfigureTransferPolicy(CURL *curl, const CurlSetoptOperations &operations)
	    -> bool;

	struct DownloadModelsDependencies {
		DownloadFileFn                         download_file        = nullptr;
		ModelFileOwnerUidFn                    model_file_owner_uid = nullptr;
		Sha256FileFn                           sha256_file          = Sha256FileDescriptor;
		InspectFileFn                          inspect_file         = InspectOpenFile;
		std::span<const OpenCvModelDescriptor> models               = OfficialOpencvModels();
		file_security_internal::ValidationRoot validation_root{};
	};

	enum class ExistingModelAction : std::uint8_t {
		kDownload,
		kSkip,
		kAbort,
	};

	[[nodiscard]] auto InspectExistingModel(const AbsolutePath               &destination,
	                                        const OpenCvModelDescriptor      &model,
	                                        std::optional<uid_t>              owner_uid,
	                                        const DownloadModelsDependencies &dependencies)
	    -> ExistingModelAction;

	[[nodiscard]] auto DownloadModelsWriteCallback(void *contents, std::size_t size,
	                                               std::size_t nmemb, void *userp) -> std::size_t;

	[[nodiscard]] auto
	DownloadModelsMainWithDependencies(const CommandInvocation          &invocation,
	                                   const DownloadModelsDependencies &dependencies) -> int;

}  // namespace howdy::native::download_models_internal
