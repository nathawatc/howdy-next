#include "internal.hpp"
#include "protocol/compare_descriptors.hpp"
#include "protocol/compare_verdict.hpp"
#include "support/environment.hpp"
#include "support/scoped_fd.hpp"

#include <optional>
#include <string>
#include <utility>

namespace howdy::native::compare_entrypoint_private {

	// Claim each exact announcement before an open can reuse its slot, even if the other
	// announcement is missing. TakeInheritedFd sets close-on-exec. VerifyInheritedConfigFd and
	// VerifyInheritedModelFd check the files before the loaders read them.
	auto TakeRuntimeDescriptors(bool verdict_announced) noexcept -> RuntimeDescriptors {
		namespace descriptors = howdy::native::compare_descriptors;
		const auto take       = [](int fd, howdy::native::ScopedFd *owner) -> bool {
			auto received = howdy::native::TakeInheritedFd(fd);
			if (!received) {
				return false;
			}
			*owner = std::move(*received);
			return true;
		};
		RuntimeDescriptors result;
		result.protocol_mode =
		    verdict_announced ||
		    environment::HasEnv(howdy::native::compare_verdict::kEnvironmentName) ||
		    environment::HasEnv(descriptors::kConfigEnvironmentName) ||
		    environment::HasEnv(descriptors::kModelEnvironmentName);
		const bool config_announced = environment::EnvMatches(descriptors::kConfigEnvironmentName,
		                                                      descriptors::kConfigEnvironmentValue);
		const bool model_announced  = environment::EnvMatches(descriptors::kModelEnvironmentName,
		                                                      descriptors::kModelEnvironmentValue);
		const bool config_open = config_announced && take(descriptors::kConfigFd, &result.config);
		const bool model_open  = model_announced && take(descriptors::kModelFd, &result.model);
		if (!config_announced || !model_announced) {
			result.mode = RuntimeDescriptors::Mode::kNotAnnounced;
		} else if (!config_open || !model_open) {
			result.mode = RuntimeDescriptors::Mode::kNotOpen;
		} else if (!verdict_announced) {
			result.mode = RuntimeDescriptors::Mode::kNoVerdict;
		} else {
			result.mode = RuntimeDescriptors::Mode::kReady;
		}
		return result;
	}

	// Why the descriptors cannot be used, or nullopt when compare may go on.
	auto RuntimeDescriptorsError(const RuntimeDescriptors &descriptors)
	    -> std::optional<std::string> {
		namespace protocol = howdy::native::compare_descriptors;
		using Mode         = RuntimeDescriptors::Mode;
		switch (descriptors.mode) {
			case Mode::kReady:
				return std::nullopt;
			case Mode::kNotAnnounced:
				return std::string(
				           "Compare needs its config and model descriptors, announced as ") +
				       protocol::kConfigEnvironmentEntry + " and " +
				       protocol::kModelEnvironmentEntry;
			case Mode::kNotOpen:
				return std::string("An announced compare descriptor is not open");
			case Mode::kNoVerdict:
				return std::string("Compare descriptors require the verdict socket");
		}
		return std::string("Invalid compare descriptors");
	}

}  // namespace howdy::native::compare_entrypoint_private
