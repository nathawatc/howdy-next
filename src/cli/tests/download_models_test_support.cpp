#include "cli_test/download_models_test_support.hpp"

#include "download_models/internal.hpp"
#include "model_assets/opencv_model_manifest.hpp"
#include "support/fd_io.hpp"
#include "support/file_metadata.hpp"

#include <cerrno>
#include <expected>
#include <filesystem>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#include <sys/types.h>

namespace howdy::test::download_models {

	auto DependenciesState() -> DependencyState & {
		static DependencyState state;
		return state;
	}

	void ResetDependencyAttempts() {
		auto &state              = DependenciesState();
		state.download_attempts  = 0;
		state.owner_uid_attempts = 0;
		state.fstat_attempts     = 0;
		state.downloaded_urls.clear();
	}

	auto AttemptedDownloads() -> int {
		return DependenciesState().download_attempts;
	}

	auto AttemptedOwnerUidLookups() -> int {
		return DependenciesState().owner_uid_attempts;
	}

	auto FakeDownloadFile(const std::string                                           &url,
	                      howdy::native::download_models_internal::StagedDownloadFile &staged)
	    -> bool {
		(void)url;
		(void)staged;
		++DependenciesState().download_attempts;
		return false;
	}

	auto
	SuccessfulFakeDownloadFile(const std::string                                           &url,
	                           howdy::native::download_models_internal::StagedDownloadFile &staged)
	    -> bool {
		++DependenciesState().download_attempts;
		auto &state = DependenciesState();
		state.downloaded_urls.push_back(url);
		return state.download_succeeds &&
		       howdy::native::WriteAllToFd(staged.Fd().Get(), state.downloaded_content);
	}

	auto FailingSha256File(const howdy::native::ScopedFd & /*file*/) -> std::optional<std::string> {
		return std::nullopt;
	}

	auto SelectivelyFailingFstat(const howdy::native::ScopedFd &file)
	    -> std::expected<howdy::native::FileMetadata, int> {
		auto &state = DependenciesState();
		++state.fstat_attempts;
		if (state.fstat_attempts == state.failing_fstat_attempt) {
			return std::unexpected(EIO);
		}
		return howdy::native::InspectOpenFile(file);
	}

	auto TestModelFileOwnerUid() -> std::optional<uid_t> {
		++DependenciesState().owner_uid_attempts;
		return std::nullopt;
	}

	namespace {

		class StdoutRedirectGuard {
		public:
			StdoutRedirectGuard(StdoutRedirectGuard &&)                     = delete;
			auto operator=(StdoutRedirectGuard &&) -> StdoutRedirectGuard & = delete;

			explicit StdoutRedirectGuard(const std::filesystem::path &path)
			    : saved_stdout_(fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 0)) {
				if (saved_stdout_ < 0) {
					return;
				}

				const int output_fd =
				    open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, S_IRUSR | S_IWUSR);
				if (output_fd < 0) {
					close(saved_stdout_);
					saved_stdout_ = -1;
					return;
				}

				if (dup2(output_fd, STDOUT_FILENO) < 0) {
					close(output_fd);
					close(saved_stdout_);
					saved_stdout_ = -1;
					return;
				}
				close(output_fd);
			}

			StdoutRedirectGuard(const StdoutRedirectGuard &)                     = delete;
			auto operator=(const StdoutRedirectGuard &) -> StdoutRedirectGuard & = delete;

			~StdoutRedirectGuard() {
				if (Ok()) {
					(void)Restore();
				}
			}

			[[nodiscard]] auto Ok() const -> bool {
				return saved_stdout_ >= 0;
			}

			auto Restore() -> bool {
				std::cout.flush();
				const bool restored = dup2(saved_stdout_, STDOUT_FILENO) >= 0;
				const bool closed   = close(saved_stdout_) == 0;
				saved_stdout_       = -1;
				return std::cout.good() && restored && closed;
			}

		private:
			int saved_stdout_ = -1;
		};

	}  // namespace

	auto CaptureDownloadModelsStdout(
	    const std::filesystem::path &path, int *exit_code,
	    const howdy::native::download_models_internal::DownloadModelsDependencies &dependencies)
	    -> bool {
		StdoutRedirectGuard stdout_redirect(path);
		if (!stdout_redirect.Ok()) {
			return false;
		}

		auto fixture_dependencies            = dependencies;
		fixture_dependencies.validation_root = {
		    std::filesystem::current_path() / "howdy-download-models-test",
		};
		*exit_code = howdy::native::download_models_internal::DownloadModelsMainWithDependencies(
		    {}, fixture_dependencies);
		return stdout_redirect.Restore();
	}

	auto
	RunTestDownload(const DownloadPaths &paths, int *exit_code,
	                const std::span<const howdy::native::OpenCvModelDescriptor>   models,
	                const howdy::native::download_models_internal::DownloadFileFn download_file,
	                const howdy::native::download_models_internal::Sha256FileFn   sha256_file,
	                const howdy::native::download_models_internal::InspectFileFn  inspect_file)
	    -> bool {
		EnvVarGuard const models_env("HOWDY_MODELS_DIR", paths.models_dir.string());
		ResetDependencyAttempts();
		return CaptureDownloadModelsStdout(
		    paths.output, exit_code,
		    howdy::native::download_models_internal::DownloadModelsDependencies{
		        .download_file        = download_file,
		        .model_file_owner_uid = TestModelFileOwnerUid,
		        .sha256_file          = sha256_file,
		        .inspect_file         = inspect_file,
		        .models               = models,
		    });
	}

	auto RunFirstDownloadAttempt(const DownloadPaths &paths, int *exit_code) -> bool {
		EnvVarGuard const models_env("HOWDY_MODELS_DIR", paths.models_dir.string());
		ResetDependencyAttempts();
		return CaptureDownloadModelsStdout(
		    paths.output, exit_code,
		    howdy::native::download_models_internal::DownloadModelsDependencies{
		        .download_file        = FakeDownloadFile,
		        .model_file_owner_uid = TestModelFileOwnerUid,
		    });
	}

}  // namespace howdy::test::download_models
