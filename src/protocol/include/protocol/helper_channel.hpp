#pragma once

#include "support/scoped_fd.hpp"

#include <cstdint>
#include <expected>
#include <utility>

namespace howdy::native::protocol {

	enum class HelperChannelError : std::uint8_t {
		kUnavailable,
		kWrongType,
		kWrongDomain,
	};

	class HelperChannel;

	// Pins the socket before inspection so caller-side descriptor reuse cannot change its identity.
	[[nodiscard]] auto ValidateHelperChannel(int fd)
	    -> std::expected<HelperChannel, HelperChannelError>;

	class HelperChannel final {
	public:
		[[nodiscard]] auto Get() const noexcept -> int {
			return fd_.Get();
		}

	private:
		friend auto ValidateHelperChannel(int fd)
		    -> std::expected<HelperChannel, HelperChannelError>;

		explicit HelperChannel(ScopedFd fd) noexcept
		    : fd_(std::move(fd)) {}

		ScopedFd fd_;
	};

}  // namespace howdy::native::protocol
