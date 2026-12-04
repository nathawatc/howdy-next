#include "protocol/helper_channel.hpp"

#include "support/scoped_fd.hpp"

#include <expected>
#include <utility>

#include <fcntl.h>

#include <sys/socket.h>

namespace howdy::native::protocol {

	namespace {

		struct SocketProperty {
			int option;
			int expected;
		};

		auto SocketPropertyIs(const ScopedFd &fd, SocketProperty property) -> bool {
			int       value = 0;
			socklen_t size  = sizeof(value);
			return getsockopt(fd.Get(), SOL_SOCKET, property.option, &value, &size) == 0 &&
			       size == sizeof(value) && value == property.expected;
		}

	}  // namespace

	auto ValidateHelperChannel(int fd) -> std::expected<HelperChannel, HelperChannelError> {
		ScopedFd owned(fcntl(fd, F_DUPFD_CLOEXEC, 0));
		if (!owned.Valid()) {
			return std::unexpected(HelperChannelError::kUnavailable);
		}
		if (!SocketPropertyIs(owned, {.option = SO_TYPE, .expected = SOCK_SEQPACKET})) {
			return std::unexpected(HelperChannelError::kWrongType);
		}
		if (!SocketPropertyIs(owned, {.option = SO_DOMAIN, .expected = AF_UNIX})) {
			return std::unexpected(HelperChannelError::kWrongDomain);
		}
		return HelperChannel(std::move(owned));
	}

}  // namespace howdy::native::protocol
