#include "compare/entrypoint.hpp"

#include "args.hpp"
#include "base/state_trace.hpp"
#include "base/strong_types.hpp"
#include "capture_session.hpp"
#include "compare_privileges/hardening_proofs.hpp"
#include "compare_privileges/privileges.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "config/runtime_config_loader.hpp"
#include "config_file/verified_config_fd.hpp"
#include "config_schema/runtime_config.hpp"
#include "engine.hpp"
#include "entrypoint/dependencies.hpp"
#include "entrypoint/hardening_states.hpp"
#include "entrypoint/internal.hpp"
#include "logic.hpp"
#include "model_assets/verified_model_asset.hpp"
#include "processing.hpp"
#include "protocol/compare_descriptors.hpp"
#include "protocol/compare_exit.hpp"
#include "protocol/compare_verdict.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "storage/user_models.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "storage_readiness/verified_model_fd.hpp"
#include "support/cpu_topology.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"
#include "vision/darkness_report.hpp"
#include "vision/face_inference.hpp"
#include "vision/face_model.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <expected>
#include <filesystem>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include <opencv2/core/exception.hpp>
#include <opencv2/core/utility.hpp>

#include <sys/types.h>

namespace {

	namespace entrypoint_private = howdy::native::compare_entrypoint_private;
	using howdy::native::CompareExit;

	struct CompareProductionContext {
		std::reference_wrapper<howdy::native::CompareCaptureSession> capture_session;
		std::optional<howdy::native::FaceModel>                      face_model;
		std::reference_wrapper<const howdy::native::FaceConfig>      face_config;
		std::reference_wrapper<const howdy::native::VideoConfig>     video_config;
		std::reference_wrapper<howdy::native::StoredEncodings>       stored_encodings;
		std::chrono::steady_clock::time_point                        start_time;
		bool                                                         end_report   = false;
		const howdy::native::CompareEntrypointDependencies          *dependencies = nullptr;
		std::optional<howdy::native::CompareEngine>                  compare_engine;
	};

	auto InitializeModel(void *raw_context) -> bool {
		auto &context = *static_cast<CompareProductionContext *>(raw_context);
		if (context.dependencies != nullptr) {
			return howdy::native::FaceInferenceComplete(context.dependencies->inference);
		}
		const auto models_path = howdy::native::ResolveModelsDir();
		if (!models_path) {
			std::cerr << howdy::native::kFaceModelNotReadyMessage << "\n";
			return false;
		}
		auto assets = howdy::native::LoadVerifiedModelAssets(*models_path, {.owner = 0});
		if (!assets) {
			std::cerr << howdy::native::kFaceModelNotReadyMessage << "\n";
			return false;
		}
		auto const &model = context.face_model.emplace(
		    howdy::native::FaceModel::Create(context.face_config.get(), std::move(*assets)));
		if (!model.Ok()) {
			std::cerr << model.ErrorMessage() << "\n";
			return false;
		}
		return true;
	}

	auto OpenCapture(void *raw_context) -> howdy::native::CompareCaptureOpenResult {
		auto const &context = *static_cast<CompareProductionContext *>(raw_context);
		return context.capture_session.get().Open();
	}

	auto DisableTracing(const howdy::native::CompareEntrypointDependencies *dependencies)
	    -> std::expected<howdy::native::TracingDisabledProof, howdy::native::CompareSandboxResult> {
		if (dependencies == nullptr) {
			return howdy::native::DisableCompareTracing();
		}
		if (dependencies->disable_tracing != nullptr) {
			return dependencies->disable_tracing(dependencies->context);
		}
		return std::unexpected(howdy::native::CompareSandboxResult{
		    .status       = howdy::native::CompareSandboxStatus::kInvalidDependencies,
		    .error_number = EINVAL,
		});
	}

	auto DropPrivileges(void *raw_context, howdy::native::SandboxLimitsProof &&limits)
	    -> std::expected<howdy::native::DroppedPrivilegesProof,
		                 howdy::native::ComparePrivilegeError> {
		auto const &context = *static_cast<CompareProductionContext *>(raw_context);
		if (context.dependencies == nullptr) {
			return howdy::native::DropComparePrivileges(std::move(limits));
		}
		if (context.dependencies->drop_privileges != nullptr) {
			return context.dependencies->drop_privileges(context.dependencies->context,
			                                             std::move(limits));
		}
		return std::unexpected(howdy::native::ComparePrivilegeError{
		    .result = {.error_message = "Injected compare privilege operation unavailable"},
		    .tracing_failure = std::nullopt,
		});
	}

	void ConstructEngine(void *raw_context, const howdy::native::LockedDownProof &lockdown) {
		auto &context = *static_cast<CompareProductionContext *>(raw_context);
		howdy::native::FaceInferenceOperations inference;
		if (context.dependencies != nullptr) {
			inference = context.dependencies->inference;
		} else if (context.face_model.has_value()) {
			inference = howdy::native::FaceModelInferenceOperations(*context.face_model);
		} else {
			return;
		}
		context.compare_engine.emplace(
		    lockdown, context.video_config.get(), inference,
		    howdy::native::PreparedFaceMatcher(std::move(context.stored_encodings.get().encodings),
			                                   context.face_config.get().sface_metric,
			                                   context.face_config.get().sface_threshold));
	}

	void ResetTimeout(void *raw_context) {
		auto const &context = *static_cast<CompareProductionContext *>(raw_context);
		context.capture_session.get().ResetTimeoutClock();
	}

	auto WarmModel(void                                                  *raw_context,
	               [[maybe_unused]] const howdy::native::LockedDownProof &lockdown) -> bool {
		auto &context = *static_cast<CompareProductionContext *>(raw_context);
		if (context.dependencies != nullptr) {
			return context.dependencies->warm_model == nullptr
			           ? true
					   : context.dependencies->warm_model(context.dependencies->context);
		}
		if (!context.face_model.has_value()) {
			return false;
		}
		return context.face_model->WarmUpRecognizer();
	}

	auto HandleCaptureResult(CompareProductionContext                       &context,
	                         const howdy::native::CompareCaptureFrameResult &result)
	    -> std::optional<CompareExit> {
		switch (result.status) {
			case howdy::native::CompareCaptureFrameStatus::kFrameReady:
				return std::nullopt;
			case howdy::native::CompareCaptureFrameStatus::kTimeout: {
				const auto &stats = context.capture_session.get().Stats();
				const auto  exit_code =
				    howdy::native::TimeoutExit(stats.dark_frames, stats.valid_frames);
				if (exit_code == CompareExit::kTooDark) {
					howdy::native::WriteDarknessReport(
					    std::cerr, stats.dark_running_total / std::max(stats.valid_frames, 1),
					    context.video_config.get().dark_threshold);
				}
				return exit_code;
			}
			case howdy::native::CompareCaptureFrameStatus::kReadFailed:
				std::cerr << result.error_message << "\n";
				return CompareExit::kInvalidDevice;
			case howdy::native::CompareCaptureFrameStatus::kNotOpen:
			case howdy::native::CompareCaptureFrameStatus::kInvalidDependencies:
				return CompareExit::kAbort;
		}
		return CompareExit::kAbort;
	}

	enum class FrameHandling : std::uint8_t {
		kInfer,
		kSkip,
		kAbort,
		kInvalidDevice,
	};

	auto HandleFrameResult(howdy::native::CompareCaptureSession    &capture_session,
	                       const howdy::native::CompareFrameResult &result) -> FrameHandling {
		switch (result.status) {
			case howdy::native::CompareFrameStatus::kBlackFrame:
				capture_session.RecordBlackFrame();
				return FrameHandling::kSkip;
			case howdy::native::CompareFrameStatus::kTooDark:
				capture_session.RecordDarkFrame(result.brightness.darkness);
				return FrameHandling::kSkip;
			case howdy::native::CompareFrameStatus::kInvalidInput:
				std::cerr << result.error_message << "\n";
				return FrameHandling::kInvalidDevice;
			case howdy::native::CompareFrameStatus::kInvalidPreprocessed:
				std::cerr << result.error_message << "\n";
				return FrameHandling::kAbort;
			case howdy::native::CompareFrameStatus::kReady:
				capture_session.RecordReadyFrame(result.brightness.darkness);
				return FrameHandling::kInfer;
		}
		return FrameHandling::kAbort;
	}

	void EmitSuccessReport(const CompareProductionContext              &context,
	                       const howdy::native::CompareInferenceResult &result) {
		if (!context.end_report) {
			return;
		}
		const auto &stats    = context.capture_session.get().Stats();
		const auto  total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
		                           std::chrono::steady_clock::now() - context.start_time)
		                           .count();
		std::cout << "Total time: " << total_ms << "ms\n";
		std::cout << "Frames searched: " << stats.frames << "\n";
		std::cout << "Black frames ignored: " << stats.black_frames << "\n";
		std::cout << "Dark frames ignored: " << stats.dark_frames << "\n";
		std::cout << "Winning score: " << result.winning_score << "\n";
		if (result.winning_index >= 0 &&
		    std::cmp_less(result.winning_index, context.stored_encodings.get().models.size())) {
			const auto &winner = context.stored_encodings.get().models.at(
			    static_cast<std::size_t>(result.winning_index));
			std::cout << "Winning model: " << winner.id << " (\"" << winner.label << "\")\n";
		}
	}

	auto HandleInferenceResult(const CompareProductionContext              &context,
	                           const howdy::native::CompareInferenceResult &result)
	    -> std::optional<CompareExit> {
		switch (result.status) {
			case howdy::native::CompareInferenceStatus::kNoMatch:
				return std::nullopt;
			case howdy::native::CompareInferenceStatus::kMatch:
				EmitSuccessReport(context, result);
				return CompareExit::kSuccess;
			case howdy::native::CompareInferenceStatus::kInvalidPreparedFrame:
			case howdy::native::CompareInferenceStatus::kDetectionFailed:
			case howdy::native::CompareInferenceStatus::kEncodingFailed:
			case howdy::native::CompareInferenceStatus::kInvalidMatchResult:
				std::cerr << result.error_message << "\n";
				return CompareExit::kAbort;
			case howdy::native::CompareInferenceStatus::kInvalidDependencies:
				return CompareExit::kAbort;
		}
		return CompareExit::kAbort;
	}

	auto ApplySeccomp(void *raw_context, howdy::native::DroppedPrivilegesProof &&dropped)
	    -> std::expected<howdy::native::LockedDownProof, howdy::native::CompareSeccompResult> {
		auto const &context = *static_cast<CompareProductionContext *>(raw_context);
		if (context.dependencies == nullptr) {
			return howdy::native::InstallCompareSeccomp(std::move(dropped));
		}
		if (context.dependencies->apply_seccomp != nullptr) {
			return context.dependencies->apply_seccomp(context.dependencies->context,
			                                           std::move(dropped));
		}
		return std::unexpected(howdy::native::CompareSeccompResult{
		    .status = howdy::native::CompareSeccompStatus::kInvalidDependencies,
		});
	}

	auto RunFrameLoop(void *raw_context, std::function<void()> &before_first_encode)
	    -> CompareExit {
		auto &context = *static_cast<CompareProductionContext *>(raw_context);
		if (!context.compare_engine.has_value()) {
			return CompareExit::kAbort;
		}
		auto &capture_session = context.capture_session.get();
		auto &compare_engine  = *context.compare_engine;

		while (true) {
			auto capture_result = capture_session.NextFrame();
			if (const auto exit = HandleCaptureResult(context, capture_result); exit.has_value()) {
				return *exit;
			}

			const auto frame_result = compare_engine.ProcessGrayFrame(
			    std::move(capture_result.gray_frame), capture_result.frame_number);

			switch (HandleFrameResult(capture_session, frame_result)) {
				case FrameHandling::kInfer:
					break;
				case FrameHandling::kSkip:
					continue;
				case FrameHandling::kAbort:
					return CompareExit::kAbort;
				case FrameHandling::kInvalidDevice:
					return CompareExit::kInvalidDevice;
			}

			const auto inference_result =
			    compare_engine.ProcessFaceFrame(frame_result.working_frame, &before_first_encode);

			if (const auto exit = HandleInferenceResult(context, inference_result);
			    exit.has_value()) {
				return *exit;
			}

			capture_session.RestoreExposure();
		}
	}

	// Loads the runtime config from its descriptor and closes it.
	auto LoadCompareConfig([[maybe_unused]] const howdy::native::TracingDisabledProof &tracing,
	                       entrypoint_private::RuntimeDescriptors                     &descriptors,
	                       const uid_t owner_uid) -> howdy::native::RuntimeConfigLoadResult {
		const auto display =
		    std::filesystem::path(std::string("config descriptor ") +
			                      howdy::native::compare_descriptors::kConfigEnvironmentValue);
		const auto config =
		    howdy::native::VerifyInheritedConfigFd(std::move(descriptors.config), owner_uid);
		if (!config) {
			return {
			    .path          = display,
			    .error_message = howdy::native::DescribeSecureOpenError(
			        config.error(), "Config file", display, owner_uid),
			    .error_code = config.error().error_number,
			};
		}
		return howdy::native::LoadRuntimeConfigFromFd(*config, display);
	}

	// Loads the user's models from their descriptor and closes it.
	auto LoadCompareModels([[maybe_unused]] const howdy::native::TracingDisabledProof &tracing,
	                       [[maybe_unused]] const howdy::native::SandboxLimitsProof   &limits,
	                       entrypoint_private::RuntimeDescriptors                     &descriptors,
	                       const uid_t owner_uid) -> howdy::native::UserModelLoadResult {
		const auto display =
		    std::filesystem::path(std::string("user model descriptor ") +
			                      howdy::native::compare_descriptors::kModelEnvironmentValue);
		const auto model =
		    howdy::native::VerifyInheritedModelFd(std::move(descriptors.model), owner_uid);
		if (!model) {
			return {
			    .status        = howdy::native::UserModelStatus::kInsecurePath,
			    .error_message = howdy::native::DescribeSecureOpenError(
			        model.error(), "User model file", display, owner_uid),
			};
		}
		return howdy::native::LoadUserModelsFromFd(*model, display,
		                                           howdy::native::FaceModel::kBackendName,
		                                           howdy::native::FaceModel::kSfaceModel);
	}

	// Returns an early exit code for --help or parse errors, or nullopt to continue the scan.
	auto ParseEntrypointArgs([[maybe_unused]] const howdy::native::TracingDisabledProof &tracing,
	                         int argc, char **argv, bool protocol_mode) -> std::optional<int> {
		const auto parse_result = howdy::native::ParseCompareArgs(
		    argc, argv,
		    protocol_mode ? howdy::native::CompareArgsMode::kProtocol
			              : howdy::native::CompareArgsMode::kStandalone);
		if (parse_result.status == howdy::native::CompareArgsStatus::kHelp) {
			if (protocol_mode) {
				return static_cast<int>(CompareExit::kAbort);
			}
			std::cout << parse_result.message;
			return static_cast<int>(parse_result.exit_code);
		}
		if (parse_result.status == howdy::native::CompareArgsStatus::kError) {
			if (!parse_result.message.empty()) {
				std::cerr << parse_result.message;
			}
			return static_cast<int>(parse_result.exit_code);
		}
		return std::nullopt;
	}

	auto RunCompareEntrypointBody(int argc, char **argv, const uid_t trusted_owner_uid,
	                              const howdy::native::CompareEntrypointDependencies *dependencies,
	                              entrypoint_private::RuntimeDescriptors &descriptors) -> int {
		try {
			const auto start_time = std::chrono::steady_clock::now();
			// First thing in the body: the model and config descriptors are already open.
			const auto trace =
			    dependencies == nullptr ? howdy::native::StateTraceSink{} : dependencies->trace;
			using entrypoint_private::TraceHardening;
			using enum entrypoint_private::HardeningState;
			const auto tracing = DisableTracing(dependencies);
			if (!tracing) {
				TraceHardening<kBegin, kRefused>(trace);
				entrypoint_private::ReportSandboxFailure(tracing.error());
				return static_cast<int>(CompareExit::kAbort);
			}
			TraceHardening<kBegin, kTracingDisabled>(trace);
			if (const auto arg_exit =
			        ParseEntrypointArgs(*tracing, argc, argv, descriptors.protocol_mode);
			    arg_exit.has_value()) {
				return *arg_exit;
			}
			if (const auto error = entrypoint_private::RuntimeDescriptorsError(descriptors)) {
				std::cerr << *error << "\n";
				return static_cast<int>(CompareExit::kAbort);
			}
			auto config_result = LoadCompareConfig(*tracing, descriptors, trusted_owner_uid);
			if (config_result.status != howdy::native::RuntimeConfigLoadStatus::kOk ||
			    !config_result.config.has_value()) {
				std::cerr << config_result.error_message << "\n";
				return static_cast<int>(CompareExit::kAbort);
			}
			const auto &config = *config_result.config;

			auto limits = howdy::native::ApplyCompareSandbox(
			    *tracing, howdy::native::TimeoutSeconds{config.video.timeout});
			if (!limits) {
				TraceHardening<kTracingDisabled, kRefused>(trace);
				entrypoint_private::ReportSandboxFailure(limits.error());
				return static_cast<int>(CompareExit::kAbort);
			}

			TraceHardening<kTracingDisabled, kLimitsApplied>(trace);
			auto loaded_models =
			    LoadCompareModels(*tracing, *limits, descriptors, trusted_owner_uid);
			switch (loaded_models.status) {
				case howdy::native::UserModelStatus::kOk:
					break;
				case howdy::native::UserModelStatus::kNoModel:
				case howdy::native::UserModelStatus::kNoModelDirectory:
					return static_cast<int>(CompareExit::kNoFaceModel);
				case howdy::native::UserModelStatus::kIncompatibleBackend:
				case howdy::native::UserModelStatus::kIncompatibleModel:
					std::cerr << loaded_models.error_message << "\n";
					return static_cast<int>(CompareExit::kNoFaceModel);
				case howdy::native::UserModelStatus::kParseError:
				case howdy::native::UserModelStatus::kInvalidShape:
				case howdy::native::UserModelStatus::kOversized:
				case howdy::native::UserModelStatus::kInsecurePath:
				case howdy::native::UserModelStatus::kInvalidUser:
				case howdy::native::UserModelStatus::kLockFailed:
				case howdy::native::UserModelStatus::kWriteFailed:
				case howdy::native::UserModelStatus::kAtomicExchangeUnsupported:
				case howdy::native::UserModelStatus::kDeleteFailed:
				case howdy::native::UserModelStatus::kDurabilityUncertain:
				case howdy::native::UserModelStatus::kCommitStateUncertain:
				case howdy::native::UserModelStatus::kDirectoryCreateFailed:
				case howdy::native::UserModelStatus::kModelChanged:
					if (!loaded_models.error_message.empty()) {
						std::cerr << loaded_models.error_message << "\n";
					}
					return static_cast<int>(CompareExit::kAbort);
			}
			// No default above so -Wswitch still flags new enumerators; an out-of-range value
			// at runtime fails closed here instead of falling through to the scan.
			if (loaded_models.status != howdy::native::UserModelStatus::kOk) {
				return static_cast<int>(CompareExit::kAbort);
			}

			if (!howdy::native::ConfigureFaceModelEnvironment()) {
				std::cerr << howdy::native::kOpenCvDnnEngineConfigErrorMessage << "\n";
				return static_cast<int>(CompareExit::kAbort);
			}

			cv::setNumThreads(howdy::native::AvailableThreadCount());

			std::optional<howdy::native::CompareCaptureSession> capture_session;
			if (dependencies == nullptr) {
				capture_session.emplace(config.video);
			} else {
				capture_session.emplace(config.video, dependencies->capture);
			}

			CompareProductionContext processing_context{
			    .capture_session  = std::ref(*capture_session),
			    .face_model       = std::nullopt,
			    .face_config      = std::cref(config.face),
			    .video_config     = std::cref(config.video),
			    .stored_encodings = std::ref(loaded_models.stored),
			    .start_time       = start_time,
			    .end_report       = config.debug.end_report,
			    .dependencies     = dependencies,
			};
			const auto processing_result =
			    howdy::native::compare_processing_internal::RunCompareProcessing(
			        std::move(*limits), {
			                                .context          = &processing_context,
			                                .initialize_model = InitializeModel,
			                                .trace            = trace,
			                                .open_capture     = OpenCapture,
			                                .drop_privileges  = DropPrivileges,
			                                .apply_seccomp    = ApplySeccomp,
			                                .construct_engine = ConstructEngine,
			                                .reset_timeout    = ResetTimeout,
			                                .warm_model       = WarmModel,
			                                .run_frame_loop   = RunFrameLoop,
			                            });
			if (const auto *capture_open =
			        std::get_if<howdy::native::CompareCaptureOpenResult>(&processing_result)) {
				switch (capture_open->status) {
					case howdy::native::CompareCaptureOpenStatus::kOpenFailed:
						std::cerr << capture_open->error_message << "\n";
						return static_cast<int>(CompareExit::kInvalidDevice);
					case howdy::native::CompareCaptureOpenStatus::kInvalidDependencies:
					case howdy::native::CompareCaptureOpenStatus::kOk:
						return static_cast<int>(CompareExit::kAbort);
				}
			}
			if (const auto *privilege_error =
			        std::get_if<howdy::native::ComparePrivilegeError>(&processing_result)) {
				if (privilege_error->tracing_failure) {
					entrypoint_private::ReportSandboxFailure(*privilege_error->tracing_failure);
				}
				std::cerr << "Failed to drop compare privileges: "
				          << privilege_error->result.error_message << "\n";
				return static_cast<int>(CompareExit::kAbort);
			}
			return static_cast<int>(std::get<CompareExit>(processing_result));

		} catch (const cv::Exception &error) {
			return static_cast<int>(howdy::native::CompareAbortFromCvException(
			    error, std::cerr, "authentication compare path"));
		} catch (const std::exception &error) {
			return static_cast<int>(howdy::native::CompareAbortFromException(
			    error, std::cerr, "authentication compare path"));
		} catch (...) {
			return static_cast<int>(howdy::native::CompareAbortFromUnknownException(
			    std::cerr, "authentication compare path"));
		}
	}

	// Every entry point goes through here, so the verdict socket and the runtime descriptors are
	// checked once, before compare opens anything, and the verdict is reported once, after the
	// exit code is known.
	auto RunCompareEntrypointImpl(int argc, char **argv, const uid_t trusted_owner_uid,
	                              const howdy::native::CompareEntrypointDependencies *dependencies)
	    -> int {
		const auto socket = howdy::native::compare_verdict::FindVerdictSocket();
		entrypoint_private::RuntimeDescriptors descriptors =
		    entrypoint_private::TakeRuntimeDescriptors(socket.IsAnnounced());
		const int exit_code =
		    RunCompareEntrypointBody(argc, argv, trusted_owner_uid, dependencies, descriptors);
		// A body that returned early leaves them open; close them before the verdict.
		descriptors.config.Reset();
		descriptors.model.Reset();
		// Flushing can still end compare (SIGPIPE on a closed output), so it happens before the
		// verdict, which has to be the last thing compare does.
		std::cout.flush();
		std::cerr.flush();
		(void)std::fflush(nullptr);
		return socket.Report(exit_code);
	}

}  // namespace

auto howdy::native::RunCompareEntrypoint(int argc, char **argv, const uid_t trusted_owner_uid)
    -> int {
	return RunCompareEntrypointImpl(argc, argv, trusted_owner_uid, nullptr);
}

auto howdy::native::RunCompareEntrypointWithDependencies(
    int argc, char **argv, const uid_t trusted_owner_uid,
    const CompareEntrypointDependencies &dependencies) -> int {
	return RunCompareEntrypointImpl(argc, argv, trusted_owner_uid, &dependencies);
}
