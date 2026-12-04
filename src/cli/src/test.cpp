#include "test.hpp"

#include "base/user_names.hpp"
#include "command_catalog/command_invocation.hpp"
#include "config/runtime_config_loader.hpp"
#include "config_defaults/default_runtime_config.hpp"
#include "config_schema/runtime_config.hpp"
#include "model_assets/validated_model_asset.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "storage/user_model_store.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "support/capture_device_path.hpp"
#include "support/credentials.hpp"
#include "support/environment.hpp"
#include "support/invoking_user.hpp"
#include "support/invoking_user_env.hpp"
#include "support/privilege_drop.hpp"
#include "test/internal.hpp"
#include "test/preview_renderer.hpp"
#include "test/preview_session.hpp"
#include "vision/capture_exposure.hpp"
#include "vision/face_model.hpp"
#include "vision/preview_engine.hpp"
#include "vision/video_capture.hpp"
#include "with_model_user.hpp"

#include <chrono>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include <opencv2/core/mat.hpp>

namespace {

	namespace test_cli_internal = howdy::native::test_cli_internal;

	struct TestProductionContext {
		howdy::native::UserModelStore                         store;
		std::optional<howdy::native::FaceModel>               face_model;
		std::optional<howdy::native::VideoCapture>            capture;
		std::optional<test_cli_internal::TestPreviewRenderer> renderer;
		howdy::native::UserModelLoadResult                    loaded_models;
		cv::Mat                                               prefetched_gray_frame;
		int                                                   exposure = -1;
	};

	auto DropToInvokingGuiUser() -> bool {
		if (howdy::native::credentials::EffectiveUid() != 0) {
			return true;
		}

		const auto invoking_identity = howdy::native::ResolveInvokingIdentity();
		if (invoking_identity.status != howdy::native::InvokingIdentityStatus::kResolved ||
		    !invoking_identity.user.has_value()) {
			return false;
		}

		const auto &invoking_user = *invoking_identity.user;
		if (!howdy::native::DropPrivilegesPermanently(invoking_user)) {
			return false;
		}
		howdy::native::ResetInvokingUserGuiEnvironment(invoking_user);
		return true;
	}

	// The display check runs before the permanent drop because the camera must still open
	// as root, so the ~/.Xauthority and /run/user/<uid> probe cannot simply move after
	// setuid. Probing under the invoking user's effective IDs keeps root from following
	// user-controlled symlinks, while the retained saved UID 0 lets preflight continue as
	// root until DropToInvokingGuiUser. Returns an error message on failure.
	auto PrepareInvokingGuiEnvironmentImpl(test_cli_internal::PrepareGuiProbeFn probe)
	    -> std::optional<std::string> {
		if (howdy::native::credentials::EffectiveUid() != 0) {
			return std::nullopt;
		}
		if (probe == nullptr) {
			return "Missing GUI probe callback";
		}

		const auto invoking_identity = howdy::native::ResolveInvokingIdentity();
		if (invoking_identity.status != howdy::native::InvokingIdentityStatus::kResolved ||
		    !invoking_identity.user.has_value()) {
			return std::nullopt;
		}
		auto identity = howdy::native::AssumeEffectiveIdentity(*invoking_identity.user);
		if (!identity) {
			return "Failed to assume invoking credentials for the GUI probe";
		}
		try {
			probe(*invoking_identity.user);
		} catch (...) {
			if (!identity->Restore()) {
				std::cerr << "Failed to restore credentials after the GUI probe\n";
			}
			throw;
		}
		if (!identity->Restore()) {
			std::cerr << "Failed to restore credentials after the GUI probe\n";
			return "Failed to restore credentials after the GUI probe";
		}
		return std::nullopt;
	}

	auto HasGraphicalDisplayEnvironment() -> bool {
		return test_cli_internal::HasGraphicalDisplayEnvironment(
		    howdy::native::environment::GetEnv("DISPLAY").value_or(""),
		    howdy::native::environment::GetEnv(howdy::native::kWaylandDisplayEnvironmentVariable)
		        .value_or(""),
		    howdy::native::environment::GetEnv(howdy::native::kXdgRuntimeDirEnvironmentVariable)
		        .value_or(""));
	}

	auto TestCliLoadRuntimeConfigDependency([[maybe_unused]] void *context)
	    -> howdy::native::RuntimeConfigLoadResult {
		return howdy::native::LoadRuntimeConfig();
	}

	auto FaceModelReadyDependency(void *context, const howdy::native::RuntimeConfig &config,
	                              const std::string &user)
	    -> test_cli_internal::TestPreflightOperationResult {
		auto *production_context = static_cast<TestProductionContext *>(context);
		if (production_context == nullptr) {
			return test_cli_internal::TestPreflightOperationResult{
			    .error_message = howdy::native::kFaceModelNotInitializedMessage,
			};
		}

		const auto models_path = howdy::native::ResolveModelsDir();
		if (!models_path) {
			return test_cli_internal::TestPreflightOperationResult{
			    .error_message = howdy::native::kFaceModelNotReadyMessage,
			};
		}
		auto assets = howdy::native::LoadValidatedModelAssets(*models_path, {.owner = 0});
		if (!assets) {
			return test_cli_internal::TestPreflightOperationResult{
			    .error_message = howdy::native::kFaceModelNotReadyMessage,
			};
		}
		auto const &face_model = production_context->face_model.emplace(
		    howdy::native::FaceModel::Create(config.face, std::move(*assets)));
		if (!face_model.Ok()) {
			return test_cli_internal::TestPreflightOperationResult{
			    .error_message = face_model.ErrorMessage(),
			};
		}

		production_context->loaded_models = howdy::native::UserModelLoadResult{};
		if (!user.empty()) {
			production_context->loaded_models =
			    howdy::native::WithModelUser(user,
				                             [&](const howdy::native::ModelUserName &name)
				                                 -> howdy::native::UserModelLoadResult {
				                                 return production_context->store.LoadModels(
				                                     name, howdy::native::FaceModel::kBackendName,
				                                     howdy::native::FaceModel::kSfaceModel);
			                                 });
			const auto warning =
			    test_cli_internal::UserModelLoadWarning(production_context->loaded_models.status);
			if (!warning.empty()) {
				std::cout << warning << "\n";
			}
		}

		test_cli_internal::ReplaceTestPreviewRenderer(
		    production_context->renderer, config.video,
		    production_context->loaded_models.stored.models);
		return test_cli_internal::TestPreflightOperationResult{.ok = true};
	}

	auto HasGraphicalDisplayDependency([[maybe_unused]] void *context) -> bool {
		return HasGraphicalDisplayEnvironment();
	}

	auto OpenCameraDependency(void *context, const howdy::native::RuntimeConfig &config,
	                          const std::string &device_path)
	    -> test_cli_internal::TestPreflightOperationResult {
		auto *production_context = static_cast<TestProductionContext *>(context);
		if (production_context == nullptr) {
			return test_cli_internal::TestPreflightOperationResult{
			    .error_message = "Camera was not initialized",
			};
		}

		auto settings        = howdy::native::LoadCaptureSettings(config.video);
		settings.device_path = device_path;
		auto &capture        = production_context->capture.emplace(settings);
		if (!capture.Open(howdy::native::ResolveCaptureDevice(capture.ConfiguredDevice()))) {
			return test_cli_internal::TestPreflightOperationResult{
			    .error_message = capture.ErrorMessage(),
			};
		}
		return test_cli_internal::TestPreflightOperationResult{.ok = true};
	}

	auto ReadCameraDependency(void *context) -> bool {
		auto *production_context = static_cast<TestProductionContext *>(context);
		if (production_context == nullptr || !production_context->capture.has_value()) {
			return false;
		}
		cv::Mat frame;
		return production_context->capture->Read(frame, &production_context->prefetched_gray_frame);
	}

	auto ReadPreviewGrayFrameDependency(void *context, cv::Mat &gray_frame) -> bool {
		auto *production_context = static_cast<TestProductionContext *>(context);
		if (production_context == nullptr || !production_context->capture.has_value()) {
			return false;
		}
		cv::Mat frame;
		return production_context->capture->Read(frame, &gray_frame);
	}

	void RestorePreviewExposureDependency(void *context) {
		auto *production_context = static_cast<TestProductionContext *>(context);
		if (production_context == nullptr || !production_context->capture.has_value()) {
			return;
		}
		howdy::native::ApplyManualExposure(
		    production_context->exposure, [production_context](int property, double value) -> bool {
			    return production_context->capture->Set(property, value);
		    });
	}

	auto SwitchGuiUserDependency([[maybe_unused]] void *context) -> bool {
		return DropToInvokingGuiUser();
	}

	void InitializeGuiDependency(void *context) {
		auto *production_context = static_cast<TestProductionContext *>(context);
		if (production_context != nullptr && production_context->renderer.has_value()) {
			production_context->renderer->Initialize();
		}
	}

	auto PresentPreviewFrameDependency(void                                           *context,
	                                   const howdy::native::PreviewFrameResult        &frame_result,
	                                   const test_cli_internal::TestPreviewFrameStats &stats)
	    -> bool {
		return static_cast<test_cli_internal::TestPreviewRenderer *>(context)->Present(frame_result,
		                                                                               stats);
	}

	auto PreviewSlowModeDependency(void *context) -> bool {
		return static_cast<test_cli_internal::TestPreviewRenderer *>(context)->SlowMode();
	}

	auto PreviewNowDependency([[maybe_unused]] void *context)
	    -> std::chrono::steady_clock::time_point {
		return std::chrono::steady_clock::now();
	}

	void PreviewSleepDependency([[maybe_unused]] void    *context,
	                            std::chrono::milliseconds duration) {
		std::this_thread::sleep_for(duration);
	}

	auto RunPreviewDependency(void *context, const howdy::native::RuntimeConfig &config,
	                          const std::string &user, const std::string &device_path)
	    -> test_cli_internal::TestPreviewResult {
		auto *production_context = static_cast<TestProductionContext *>(context);
		if (production_context == nullptr) {
			return test_cli_internal::TestPreviewResult{
			    .status        = test_cli_internal::TestPreviewStatus::kFaceModelError,
			    .error_message = howdy::native::kFaceModelNotInitializedMessage,
			};
		}
		test_cli_internal::PreviewCleanup const cleanup{production_context->renderer,
		                                                production_context->capture};

		if (auto probe_error = test_cli_internal::PrepareInvokingGuiEnvironment()) {
			return test_cli_internal::TestPreviewResult{
			    .status        = test_cli_internal::TestPreviewStatus::kGuiUserError,
			    .error_message = std::move(*probe_error),
			};
		}

		auto preflight_result = test_cli_internal::RunPreviewPreflight(
		    config, user,
		    test_cli_internal::TestPreviewPreflightDependencies{
		        .context               = production_context,
		        .face_model_ready      = FaceModelReadyDependency,
		        .has_graphical_display = HasGraphicalDisplayDependency,
		        .open_camera           = OpenCameraDependency,
		        .read_camera           = ReadCameraDependency,
		        .switch_gui_user       = SwitchGuiUserDependency,
		        .initialize_gui        = InitializeGuiDependency,
		    },
		    device_path);
		if (preflight_result.status != test_cli_internal::TestPreviewStatus::kOk) {
			return preflight_result;
		}
		if (!production_context->face_model.has_value() ||
		    !production_context->capture.has_value() || !production_context->renderer.has_value()) {
			return {
			    .status        = test_cli_internal::TestPreviewStatus::kFaceModelError,
			    .error_message = "Test preview was not initialized",
			};
		}

		production_context->exposure               = config.video.exposure;
		auto                        &face_model    = *production_context->face_model;
		auto                        &loaded_models = production_context->loaded_models;
		howdy::native::PreviewEngine preview_engine(
		    config.video,
		    {
		        .inference = howdy::native::FaceModelInferenceOperations(face_model),
		    },
		    howdy::native::PreparedFaceMatcher(std::move(loaded_models.stored.encodings),
			                                   config.face.sface_metric,
			                                   config.face.sface_threshold),
		    loaded_models.stored.models.size(),
		    loaded_models.status == howdy::native::UserModelStatus::kOk);

		test_cli_internal::TestPreviewSession preview_session(
		    config.video, preview_engine,
		    {
		        .capture_context  = production_context,
		        .read_gray_frame  = ReadPreviewGrayFrameDependency,
		        .restore_exposure = RestorePreviewExposureDependency,
		        .renderer_context = &*production_context->renderer,
		        .present          = PresentPreviewFrameDependency,
		        .slow_mode        = PreviewSlowModeDependency,
		        .clock_context    = nullptr,
		        .now              = PreviewNowDependency,
		        .sleep_context    = nullptr,
		        .sleep            = PreviewSleepDependency,
		    });
		return test_cli_internal::RunPreviewSessionWithRetainedFrame(
		    preview_session, production_context->prefetched_gray_frame);
	}

}  // namespace

namespace howdy::native::test_cli_internal {

	auto PrepareInvokingGuiEnvironment(PrepareGuiProbeFn probe) -> std::optional<std::string> {
		return PrepareInvokingGuiEnvironmentImpl(probe);
	}

}  // namespace howdy::native::test_cli_internal

auto TestMain(const howdy::native::CommandInvocation &invocation) -> int {
	TestProductionContext production_context{.store = howdy::native::UserModelStore::Production()};
	return howdy::native::test_cli_internal::TestMainWithDependencies(
	    invocation, howdy::native::test_cli_internal::TestDependencies{
	                    .context             = &production_context,
	                    .load_runtime_config = TestCliLoadRuntimeConfigDependency,
	                    .run_preview         = RunPreviewDependency,
	                });
}
