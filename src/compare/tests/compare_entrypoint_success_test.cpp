#include "capture_session.hpp"
#include "compare_privileges/hardening_proofs.hpp"
#include "compare_privileges/privileges.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "compare_test/compare_descriptor_test_support.hpp"
#include "compare_test/compare_entrypoint_hooks.hpp"
#include "entrypoint/hardening_states.hpp"
#include "model_assets/opencv_model_manifest.hpp"
#include "protocol/compare_descriptors.hpp"
#include "protocol/compare_exit.hpp"
#include "protocol/compare_verdict.hpp"
#include "state_trace_test.hpp"
#include "test_support.hpp"
#include "vision/face_detection.hpp"
#include "vision/face_encoding.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include <opencv2/core/hal/interface.h>
#include <opencv2/core/mat.hpp>
#include <opencv2/core/types.hpp>
#include <opencv2/imgproc.hpp>

#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifndef HOWDY_PACKAGED_CONFIG_PATH
#	error "HOWDY_PACKAGED_CONFIG_PATH must be defined by CMake"
#endif
#ifndef HOWDY_COMPARE_SUCCESS_ROOT
#	error "HOWDY_COMPARE_SUCCESS_ROOT must be defined by CMake"
#endif

namespace {
	namespace fs = std::filesystem;

	struct FixtureContext {
		int              open_calls    = 0;
		int              read_calls    = 0;
		int              prepare_calls = 0;
		int              detect_calls  = 0;
		int              encode_calls  = 0;
		int              drop_calls    = 0;
		int              seccomp_calls = 0;
		int              tracing_calls = 0;
		int              traced_call   = 0;
		std::atomic<int> warm_calls{0};
		bool             encoded_after_warm = false;
		float            probe_value        = 1.0F;
	};

	auto OpenCapture(void *raw_context) -> bool {
		++static_cast<FixtureContext *>(raw_context)->open_calls;
		return true;
	}

	auto WarmUpCapture([[maybe_unused]] void *raw_context) -> bool {
		return true;
	}

	auto SetProperty([[maybe_unused]] void                          *raw_context,
	                 [[maybe_unused]] howdy::native::CaptureProperty property) -> bool {
		return true;
	}

	auto ReadGrayFrame(void *raw_context, cv::Mat &frame) -> bool {
		auto &context = *static_cast<FixtureContext *>(raw_context);
		if (++context.read_calls != 1) {
			return false;
		}
		frame = cv::Mat(32, 32, CV_8UC1, cv::Scalar(180));
		return true;
	}

	// NOLINTNEXTLINE(modernize-use-string-view): must match the std::string-returning callback type
	auto CaptureError([[maybe_unused]] void *raw_context) -> std::string {
		return "Unexpected second capture read";
	}

	auto FixedNow([[maybe_unused]] void *raw_context) -> std::chrono::steady_clock::time_point {
		return {};
	}

	auto PrepareFrame(void *raw_context, const cv::Mat &frame) -> cv::Mat {
		++static_cast<FixtureContext *>(raw_context)->prepare_calls;
		cv::Mat color;
		cv::cvtColor(frame, color, cv::COLOR_GRAY2BGR);
		return color;
	}

	auto DetectFaces(void *raw_context, [[maybe_unused]] const cv::Mat &frame)
	    -> howdy::native::FaceDetectionResult {
		++static_cast<FixtureContext *>(raw_context)->detect_calls;
		return {
		    .status = howdy::native::FaceDetectionStatus::kOk,
		    .detections =
		        {
		            {
		                .box        = cv::Rect2f(2.0F, 2.0F, 10.0F, 10.0F),
		                .landmarks  = {},
		                .confidence = 0.95F,
		            },
		        },
		};
	}

	auto EncodeFace(void *raw_context, [[maybe_unused]] const cv::Mat &frame,
	                [[maybe_unused]] const howdy::native::FaceDetection &face)
	    -> howdy::native::FaceEncodingResult {
		auto &context = *static_cast<FixtureContext *>(raw_context);
		++context.encode_calls;
		context.encoded_after_warm = context.warm_calls.load() == 1;
		return {
		    .status   = howdy::native::FaceEncodingStatus::kOk,
		    .encoding = std::vector<float>(howdy::native::kSfaceEmbeddingSize, context.probe_value),
		    .error_message = {},
		};
	}

	auto DropPrivileges(void *raw_context) -> howdy::native::ComparePrivilegeResult {
		++static_cast<FixtureContext *>(raw_context)->drop_calls;
		return {.status = howdy::native::ComparePrivilegeStatus::kOk};
	}

	auto WarmModel(void *raw_context) -> bool {
		++static_cast<FixtureContext *>(raw_context)->warm_calls;
		return true;
	}

	auto DisableTracing(void *raw_context) -> howdy::native::CompareSandboxResult {
		auto &context = *static_cast<FixtureContext *>(raw_context);
		if (++context.tracing_calls == context.traced_call) {
			return {.status = howdy::native::CompareSandboxStatus::kTracerAttached};
		}
		return {};
	}

	auto ApplySeccomp(void *raw_context) -> howdy::native::CompareSeccompResult {
		++static_cast<FixtureContext *>(raw_context)->seccomp_calls;
		return {};
	}

	auto UnsupportedSeccomp(void *raw_context) -> howdy::native::CompareSeccompResult {
		++static_cast<FixtureContext *>(raw_context)->seccomp_calls;
		return {
		    .status       = howdy::native::CompareSeccompStatus::kUnsupported,
		    .error_number = ENOSYS,
		};
	}

	auto UnsupportedArchitectureSeccomp(void *raw_context) -> howdy::native::CompareSeccompResult {
		++static_cast<FixtureContext *>(raw_context)->seccomp_calls;
		return {
		    .status       = howdy::native::CompareSeccompStatus::kUnsupportedArchitecture,
		    .error_number = 0,
		};
	}

	auto FailedSeccomp(void *raw_context) -> howdy::native::CompareSeccompResult {
		++static_cast<FixtureContext *>(raw_context)->seccomp_calls;
		return {
		    .status       = howdy::native::CompareSeccompStatus::kInstallationFailure,
		    .error_number = ENOMEM,
		};
	}

	auto InvalidSeccomp(void *raw_context) -> howdy::native::CompareSeccompResult {
		++static_cast<FixtureContext *>(raw_context)->seccomp_calls;
		return {
		    .status       = howdy::native::CompareSeccompStatus::kInvalidDependencies,
		    .error_number = EINVAL,
		};
	}

	auto DependenciesFor(FixtureContext &context)
	    -> howdy::test::compare::CompareEntrypointTestHooks {
		return {
		    .capture =
		        {
		            .capture_context = &context,
		            .open_capture    = OpenCapture,
		            .warm_up_capture = WarmUpCapture,
		            .read_gray_frame = ReadGrayFrame,
		            .error_message   = CaptureError,
		            .set_property    = SetProperty,
		            .clock_context   = &context,
		            .now             = FixedNow,
		        },
		    .inference =
		        {
		            .context       = &context,
		            .prepare_frame = PrepareFrame,
		            .detect_faces  = DetectFaces,
		            .encode_face   = EncodeFace,
		        },
		    .context         = &context,
		    .drop_privileges = DropPrivileges,
		    .warm_model      = WarmModel,
		    .apply_seccomp   = ApplySeccomp,
		    .disable_tracing = DisableTracing,
		};
	}

	auto PrepareFixture(const fs::path &root) -> bool {
		std::error_code error;
		fs::remove_all(root, error);
		error.clear();
		if (!fs::create_directories(root / "models", error) || error) {
			return false;
		}
		fs::copy_file(HOWDY_PACKAGED_CONFIG_PATH, root / "config.ini", error);
		if (error) {
			return false;
		}
		std::string config = howdy::test::ReadFile(root / "config.ini");
		const auto  report = config.find("end_report = false");
		if (report == std::string::npos) {
			return false;
		}
		config.replace(report, sizeof("end_report = false") - 1, "end_report = true");
		if (!howdy::test::WriteFile(root / "config.ini", config)) {
			return false;
		}
		std::string model =
		    std::string(
		        R"([{"id":7,"time":1,"label":"fixture","backend":"opencv_dnn_sface","metric":"cosine","model":")") +
		    std::string(howdy::native::kSfaceModelDescriptor.filename) + R"(","data":[[)";
		for (std::size_t index = 0; index < howdy::native::kSfaceEmbeddingSize; ++index) {
			if (index != 0) {
				model += ',';
			}
			model += "1.0";
		}
		model += "]] }]";
		const auto model_path = root / "models" / "fixture-user.dat";
		return howdy::test::WriteFile(model_path, model) && chmod(root.c_str(), 0755) == 0 &&
		       chmod((root / "models").c_str(), 0755) == 0 &&
		       chmod((root / "config.ini").c_str(), 0644) == 0 &&
		       chmod(model_path.c_str(), 0600) == 0;
	}

	// Runs compare as PAM does: config at fd 4, model at fd 5, the verdict socket at fd 3, all
	// announced, with the user as the only argument.
	class DescriptorRun {
	public:
		explicit DescriptorRun(fs::path root)
		    : root_(std::move(root)) {}

		auto operator()(uid_t                                                   owner,
		                const howdy::test::compare::CompareEntrypointTestHooks &dependencies)
		    -> int {
			namespace descriptors = howdy::native::compare_descriptors;
			namespace verdict     = howdy::native::compare_verdict;
			using howdy::test::compare::OpenAboveProtocol;
			using howdy::test::compare::ScopedDescriptorAt;
			const auto config = OpenAboveProtocol(root_ / "config.ini", O_RDONLY);
			const auto model  = OpenAboveProtocol(root_ / "models" / "fixture-user.dat", O_RDONLY);
			const auto pair   = howdy::test::compare::MakeVerdictPair();
			const ScopedDescriptorAt   verdict_at(verdict::kFd, pair.compare_end.Get());
			const ScopedDescriptorAt   config_at(descriptors::kConfigFd, config.Get());
			const ScopedDescriptorAt   model_at(descriptors::kModelFd, model.Get());
			std::array<std::string, 2> arguments{"howdy-compare", "fixture-user"};
			std::array<char *, 2>      argv{arguments.at(0).data(), arguments.at(1).data()};
			return howdy::test::compare::RunCompareEntrypointWithHooks(
			    static_cast<int>(argv.size()), argv.data(), owner, dependencies);
		}

	private:
		fs::path                               root_;
		howdy::test::ScopedEnvironmentVariable verdict_env_{
		    howdy::native::compare_verdict::kEnvironmentName,
		    howdy::native::compare_verdict::kEnvironmentValue};
		howdy::test::ScopedEnvironmentVariable config_env_{
		    howdy::native::compare_descriptors::kConfigEnvironmentName,
		    howdy::native::compare_descriptors::kConfigEnvironmentValue};
		howdy::test::ScopedEnvironmentVariable model_env_{
		    howdy::native::compare_descriptors::kModelEnvironmentName,
		    howdy::native::compare_descriptors::kModelEnvironmentValue};
	};

}  // namespace

auto main() -> int {
	using howdy::test::Expect;
	const fs::path root(HOWDY_COMPARE_SUCCESS_ROOT);
	if (!Expect(PrepareFixture(root), "prepare secure compare success fixture")) {
		return 1;
	}
	bool                       ok = true;
	DescriptorRun              run(root);
	howdy::test::StateEvidence evidence;
	namespace detail     = howdy::native::compare_entrypoint_private;
	const auto check_run = [&](std::string_view terminal, std::string_view label) -> bool {
		return evidence.CheckRun(detail::kCompareHardening, detail::HardeningStateName,
		                         {
		                             .table    = "compare_hardening",
		                             .entry    = "Begin",
		                             .terminal = terminal,
		                             .label    = label,
		                         });
	};
	const auto run_traced = [&](uid_t                                            owner,
	                            howdy::test::compare::CompareEntrypointTestHooks hooks) -> int {
		hooks.trace = evidence.Sink();
		return run(owner, hooks);
	};

	FixtureContext           success;
	const std::ostringstream report;
	int                      result = -1;
	{
		const howdy::test::StreamRedirect redirect(std::cout, report.rdbuf());
		result = run_traced(geteuid(), DependenciesFor(success));
	}
	ok &= Expect(result == static_cast<int>(howdy::native::CompareExit::kSuccess),
	             "production compare entrypoint returns kSuccess after matching fixture face");
	ok &= Expect(
	    success.open_calls == 1 && success.read_calls == 1 && success.prepare_calls == 1 &&
	        success.detect_calls == 1 && success.encode_calls == 1 && success.drop_calls == 1 &&
	        success.seccomp_calls == 1 && success.tracing_calls == 2 &&
	        success.warm_calls.load() == 1 && success.encoded_after_warm,
	    "entrypoint runs capture, preprocessing, inference, sandbox, and privilege stages");
	ok &= check_run("EngineReady", "successful compare traces hardening in order");
	ok &= Expect(report.str().contains("Winning model: 7 (\"fixture\")"),
	             "success report identifies the model read from its descriptor");

	FixtureContext rejection;
	rejection.probe_value = -1.0F;
	const std::ostringstream rejection_error;
	{
		const howdy::test::StreamRedirect redirect(std::cerr, rejection_error.rdbuf());
		result = run(geteuid(), DependenciesFor(rejection));
	}
	ok &= Expect(result == static_cast<int>(howdy::native::CompareExit::kInvalidDevice) &&
	                 rejection.read_calls == 2 && rejection.encode_calls == 1 &&
	                 rejection.seccomp_calls == 1 &&
	                 rejection_error.str().contains("Unexpected second capture read"),
	             "nonmatching embedding continues capture and does not authenticate");

	FixtureContext traced_after_drop;
	traced_after_drop.traced_call = 2;
	const std::ostringstream traced_after_drop_error;
	{
		const howdy::test::StreamRedirect redirect(std::cerr, traced_after_drop_error.rdbuf());
		result = run_traced(geteuid(), DependenciesFor(traced_after_drop));
	}
	ok &= Expect(
	    result == static_cast<int>(howdy::native::CompareExit::kAbort) &&
	        traced_after_drop.drop_calls == 1 && traced_after_drop.seccomp_calls == 0 &&
	        traced_after_drop.read_calls == 0 &&
	        traced_after_drop_error.str().contains(
	            "Compare is being traced; refusing to authenticate") &&
	        traced_after_drop_error.str().contains("tracer check after credential change failed"),
	    "tracer attached during the privilege drop aborts before seccomp or any frame");
	ok &= check_run("Refused", "post-drop tracer prevents a credential proof");

	FixtureContext unsupported;
	auto           unsupported_dependencies = DependenciesFor(unsupported);
	unsupported_dependencies.apply_seccomp  = UnsupportedSeccomp;
	const std::ostringstream unsupported_error;
	const std::ostringstream unsupported_report;
	{
		const howdy::test::StreamRedirect redirect(std::cout, unsupported_report.rdbuf(), std::cerr,
		                                           unsupported_error.rdbuf());
		result = run(geteuid(), unsupported_dependencies);
	}
	ok &= Expect(
	    result == static_cast<int>(howdy::native::CompareExit::kSuccess) &&
	        unsupported.seccomp_calls == 1 &&
	        unsupported_error.str().contains("Seccomp filter sandboxing is not supported"),
	    "best-effort seccomp logs warning and continues authentication on unsupported kernel");

	FixtureContext unsupported_arch;
	auto           unsupported_arch_dependencies = DependenciesFor(unsupported_arch);
	unsupported_arch_dependencies.apply_seccomp  = UnsupportedArchitectureSeccomp;
	const std::ostringstream unsupported_arch_error;
	const std::ostringstream unsupported_arch_report;
	{
		const howdy::test::StreamRedirect redirect(std::cout, unsupported_arch_report.rdbuf(),
		                                           std::cerr, unsupported_arch_error.rdbuf());
		result = run(geteuid(), unsupported_arch_dependencies);
	}
	ok &= Expect(result == static_cast<int>(howdy::native::CompareExit::kSuccess) &&
	                 unsupported_arch.seccomp_calls == 1 &&
	                 unsupported_arch_error.str().contains("not implemented for this build") &&
	                 !unsupported_arch_error.str().contains("Function not implemented"),
	             "unsupported-architecture build warns that the build, not the kernel, lacks a "
	             "filter and continues");

	FixtureContext failed;
	auto           failed_dependencies = DependenciesFor(failed);
	failed_dependencies.apply_seccomp  = FailedSeccomp;
	const std::ostringstream failed_error;
	{
		const howdy::test::StreamRedirect redirect(std::cerr, failed_error.rdbuf());
		result = run_traced(geteuid(), failed_dependencies);
	}
	ok &= Expect(result == static_cast<int>(howdy::native::CompareExit::kAbort) &&
	                 failed.seccomp_calls == 1 && failed.warm_calls.load() == 0 &&
	                 failed.read_calls == 0,
	             "seccomp installation failure aborts before warm-up or reading any frame");
	ok &= check_run("Refused", "filter failure prevents a lockdown proof");

	FixtureContext invalid;
	auto           invalid_dependencies = DependenciesFor(invalid);
	invalid_dependencies.apply_seccomp  = InvalidSeccomp;
	const std::ostringstream invalid_error;
	{
		const howdy::test::StreamRedirect redirect(std::cerr, invalid_error.rdbuf());
		result = run(geteuid(), invalid_dependencies);
	}
	ok &= Expect(result == static_cast<int>(howdy::native::CompareExit::kAbort) &&
	                 invalid.seccomp_calls == 1 && invalid.warm_calls.load() == 0 &&
	                 invalid.read_calls == 0 &&
	                 invalid_error.str().contains("Invalid compare seccomp dependencies"),
	             "seccomp invalid dependencies abort before warm-up or reading any frame");

	// Each fail-closed case must abort before any capture read.
	const auto expect_abort = [&](const char *label, uid_t owner, auto configure,
	                              const char *diagnostic) -> bool {
		FixtureContext context;
		auto           case_dependencies = DependenciesFor(context);
		configure(case_dependencies);
		const std::ostringstream case_error;
		int                      status = -1;
		{
			const howdy::test::StreamRedirect redirect(std::cerr, case_error.rdbuf());
			status = run(owner, case_dependencies);
		}
		return Expect(status == static_cast<int>(howdy::native::CompareExit::kAbort) &&
		                  context.read_calls == 0 && case_error.str().contains(diagnostic),
		              label);
	};
	const auto keep = [](howdy::test::compare::CompareEntrypointTestHooks &) -> void {};
	const auto fail_drop =
	    [](howdy::test::compare::CompareEntrypointTestHooks &case_dependencies) -> void {
		case_dependencies.drop_privileges = [](void *) -> howdy::native::ComparePrivilegeResult {
			return {
			    .status        = howdy::native::ComparePrivilegeStatus::kVerificationFailure,
			    .error_message = "injected",
			};
		};
	};
	const auto missing_seccomp =
	    [](howdy::test::compare::CompareEntrypointTestHooks &case_dependencies) -> void {
		case_dependencies.apply_seccomp = nullptr;
	};
	const auto traced =
	    [](howdy::test::compare::CompareEntrypointTestHooks &case_dependencies) -> void {
		case_dependencies.disable_tracing = [](void *) -> howdy::native::CompareSandboxResult {
			return {.status = howdy::native::CompareSandboxStatus::kTracerAttached};
		};
	};
	const auto missing_tracing =
	    [](howdy::test::compare::CompareEntrypointTestHooks &case_dependencies) -> void {
		case_dependencies.disable_tracing = nullptr;
	};
	{
		FixtureContext context;
		auto           hooks = DependenciesFor(context);
		traced(hooks);
		const std::ostringstream          error;
		const howdy::test::StreamRedirect redirect(std::cerr, error.rdbuf());
		ok &= Expect(run_traced(geteuid(), hooks) ==
		                     static_cast<int>(howdy::native::CompareExit::kAbort) &&
		                 context.open_calls == 0 && context.drop_calls == 0 &&
		                 error.str().contains("Compare is being traced"),
		             "initial tracer refusal prevents capture and credential drop");
		ok &= check_run("Refused", "initial tracer refusal is traced");
	}
	{
		// Lower only the soft limit so the original ceiling can be restored after the run.
		rlimit inherited{};
		if (!Expect(getrlimit(RLIMIT_NOFILE, &inherited) == 0, "inspect test FD limits")) {
			return 1;
		}
		auto lowered     = inherited;
		lowered.rlim_cur = 15;
		if (!Expect(setrlimit(RLIMIT_NOFILE, &lowered) == 0,
		            "lower FD limit below sandbox minimum")) {
			return 1;
		}
		FixtureContext                    context;
		const std::ostringstream          error;
		const howdy::test::StreamRedirect redirect(std::cerr, error.rdbuf());
		const auto                        status = run_traced(geteuid(), DependenciesFor(context));
		ok &= Expect(setrlimit(RLIMIT_NOFILE, &inherited) == 0, "restore test FD limits");
		ok &= Expect(status == static_cast<int>(howdy::native::CompareExit::kAbort) &&
		                 context.open_calls == 0 && context.drop_calls == 0 &&
		                 error.str().contains("file-descriptor limit is below"),
		             "low inherited FD limit aborts before capture or credential drop");
		ok &= check_run("Refused", "sandbox limits refusal is traced");
	}
	ok &= evidence.Finish(detail::kCompareHardening, detail::HardeningStateName,
	                      fs::path(HOWDY_COMPARE_STATE_TRACE_PATH));

	const auto config_file = root / "config.ini";
	const auto model_file  = root / "models" / "fixture-user.dat";

	ok &= expect_abort("failing privilege drop aborts before reading any frame", geteuid(),
	                   fail_drop, "Failed to drop compare privileges: injected");
	ok &= expect_abort("missing injected seccomp hook aborts instead of running unsandboxed",
	                   geteuid(), missing_seccomp, "Invalid compare seccomp dependencies");
	ok &= expect_abort("attached tracer aborts before reading any frame", geteuid(), traced,
	                   "Compare is being traced; refusing to authenticate");
	ok &= expect_abort("missing injected tracing hook aborts instead of skipping the check",
	                   geteuid(), missing_tracing, "Invalid compare sandbox dependencies");
	ok &= expect_abort("untrusted config owner aborts", geteuid() + 1, keep,
	                   "Config file must be owned by UID");
	ok &= Expect(chmod(config_file.c_str(), 0666) == 0, "make config world-writable");
	ok &= expect_abort("world-writable config aborts", geteuid(), keep,
	                   "Config file must not be group-writable");
	ok &= Expect(chmod(config_file.c_str(), 0644) == 0, "restore config mode");
	ok &= Expect(chmod(model_file.c_str(), 0620) == 0, "make user model group-writable");
	ok &= expect_abort("group-writable user model aborts", geteuid(), keep,
	                   "User model file must not be group-writable");
	ok &= Expect(chmod(model_file.c_str(), 0602) == 0, "make user model world-writable");
	ok &= expect_abort("world-writable user model aborts", geteuid(), keep,
	                   "User model file must not be world-writable");
	ok &= Expect(chmod(model_file.c_str(), 0600) == 0, "restore user model mode");
	ok &= Expect(howdy::test::WriteFile(model_file, "not json") &&
	                 chmod(model_file.c_str(), 0600) == 0,
	             "write malformed user model");
	ok &= expect_abort("malformed user model aborts", geteuid(), keep,
	                   "Failed to parse user model JSON");

	std::error_code cleanup_error;
	fs::remove_all(root, cleanup_error);
	ok &= Expect(!cleanup_error, "clean compare success fixture");
	return ok ? 0 : 1;
}
