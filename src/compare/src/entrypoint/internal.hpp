#pragma once
#include "compare_privileges/hardening_proofs.hpp"
#include "compare_sandbox/sandbox.hpp"
#include "support/scoped_fd.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace howdy::native::compare_entrypoint_private {

	// The config and model descriptors PAM passed (protocol/compare_descriptors.hpp). They are
	// the only source compare reads them from; anything missing or unusable fails closed.
	struct RuntimeDescriptors {
		enum class Mode : std::uint8_t {
			kReady,
			kNotAnnounced,
			kNotOpen,
			kNoVerdict,
		};

		Mode mode = Mode::kNotAnnounced;
		// True whenever any compare protocol environment variable was set (or the verdict socket
		// was announced), so interactive --help/-h can never exit 0 or write verdict 0 in PAM mode.
		bool                    protocol_mode = false;
		howdy::native::ScopedFd config;
		howdy::native::ScopedFd model;
	};

	[[nodiscard]] auto TakeRuntimeDescriptors(bool verdict_announced) noexcept
	    -> RuntimeDescriptors;
	[[nodiscard]] auto RuntimeDescriptorsError(const RuntimeDescriptors &descriptors)
	    -> std::optional<std::string>;

	void ReportSandboxFailure(const howdy::native::CompareSandboxResult &result);
	void ReportSeccompFailure(const howdy::native::CompareSeccompResult &result);

}  // namespace howdy::native::compare_entrypoint_private
