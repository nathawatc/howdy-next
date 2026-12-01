#include "processing.hpp"

#include "base/best_effort.hpp"
#include "capture_session.hpp"
#include "compare_privileges/hardening_proofs.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "entrypoint/hardening_states.hpp"
#include "entrypoint/internal.hpp"
#include "protocol/compare_exit.hpp"

#include <exception>
#include <functional>
#include <thread>
#include <utility>

namespace howdy::native::compare_processing_internal {

	auto RunCompareProcessing(SandboxLimitsProof                 &&limits,
	                          const CompareProcessingDependencies &dependencies)
	    -> CompareProcessingResult {
		if (!limits.Valid() || dependencies.initialize_model == nullptr ||
		    dependencies.open_capture == nullptr || dependencies.drop_privileges == nullptr ||
		    dependencies.apply_seccomp == nullptr || dependencies.construct_engine == nullptr ||
		    dependencies.reset_timeout == nullptr || dependencies.warm_model == nullptr ||
		    dependencies.run_frame_loop == nullptr) {
			return CompareExit::kAbort;
		}

		bool               model_ready = false;
		std::exception_ptr model_error;
		// The camera and ONNX files require opens before seccomp; keep their startup on
		// this thread so no application worker starts before lockdown (INV-CMP-ORDER-001).
		try {
			model_ready = dependencies.initialize_model(dependencies.context);
		} catch (...) {
			model_error = std::current_exception();
		}

		CompareCaptureOpenResult capture_open;
		std::exception_ptr       capture_error;
		try {
			capture_open = dependencies.open_capture(dependencies.context);
		} catch (...) {
			capture_error = std::current_exception();
		}
		if (model_error) {
			std::rethrow_exception(model_error);
		}
		if (!model_ready) {
			return CompareExit::kAbort;
		}
		if (capture_error) {
			std::rethrow_exception(capture_error);
		}
		if (capture_open.status != CompareCaptureOpenStatus::kOk) {
			return capture_open;
		}

		using compare_entrypoint_private::TraceHardening;
		using enum compare_entrypoint_private::HardeningState;
		auto dropped = dependencies.drop_privileges(dependencies.context, std::move(limits));
		if (!dropped) {
			TraceHardening<kLimitsApplied, kRefused>(dependencies.trace);
			return std::move(dropped.error());
		}
		TraceHardening<kLimitsApplied, kCredentialsDropped>(dependencies.trace);
		const auto lockdown = dependencies.apply_seccomp(dependencies.context, std::move(*dropped));
		if (!lockdown) {
			TraceHardening<kCredentialsDropped, kRefused>(dependencies.trace);
			compare_entrypoint_private::ReportSeccompFailure(lockdown.error());
			return CompareExit::kAbort;
		}
		TraceHardening<kCredentialsDropped, kLockedDown>(dependencies.trace);
		compare_entrypoint_private::ReportSeccompFailure(lockdown->Result());

		dependencies.construct_engine(dependencies.context, *lockdown);
		TraceHardening<kLockedDown, kEngineReady>(dependencies.trace);
		dependencies.reset_timeout(dependencies.context);

		// Warm-up is optional: real inference decides the outcome, so neither a warm-up that throws
		// nor a thread that cannot start stops the scan.
		std::jthread warm_worker;
		TryBestEffort<std::exception>([&] -> void {
			warm_worker = std::jthread([&] -> void {
				TryBestEffortNoexcept([&] -> void {
					(void)dependencies.warm_model(dependencies.context, *lockdown);
				});
			});
		});
		std::function<void()> before_first_encode = [&warm_worker] -> void {
			if (warm_worker.joinable()) {
				warm_worker.join();
			}
		};
		return dependencies.run_frame_loop(dependencies.context, before_first_encode);
	}

}  // namespace howdy::native::compare_processing_internal
