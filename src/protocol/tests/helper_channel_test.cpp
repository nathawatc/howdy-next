#include "base/bit_flags.hpp"
#include "protocol/helper_channel.hpp"
#include "protocol/runtime_descriptor_message.hpp"
#include "support/scoped_fd.hpp"
#include "test_support.hpp"

#include <array>

#include <fcntl.h>

#include <sys/socket.h>

namespace {

	using howdy::native::ScopedFd;
	using howdy::native::protocol::HelperChannelError;
	using howdy::native::protocol::ValidateHelperChannel;
	using howdy::test::Expect;
	namespace message = howdy::native::runtime_descriptor_message;

	auto CheckSocketTypes() -> bool {
		bool ok = true;
		for (const int type : {SOCK_STREAM, SOCK_DGRAM, SOCK_SEQPACKET}) {
			std::array<int, 2> descriptors{};
			const int          flags = howdy::native::CombineBitsAs<int>(type, SOCK_CLOEXEC);
			if (!Expect(socketpair(AF_UNIX, flags, 0, descriptors.data()) == 0,
			            "creates UNIX socket fixture")) {
				return false;
			}

			ScopedFd       first(descriptors.at(0));
			const ScopedFd second(descriptors.at(1));
			const auto     channel = ValidateHelperChannel(first.Get());
			if (type != SOCK_SEQPACKET) {
				ok &= Expect(!channel && channel.error() == HelperChannelError::kWrongType,
				             "stream and datagram sockets cannot send helper messages");
				continue;
			}
			if (!channel) {
				ok &= Expect(false, "accepts UNIX sequenced-packet socket");
				continue;
			}
			const int descriptor_flags = fcntl(channel->Get(), F_GETFD);
			ok &= Expect(descriptor_flags >= 0 &&
			                 howdy::native::HasAnyBits(descriptor_flags, FD_CLOEXEC),
			             "channel duplicate is close-on-exec");
			first.Reset();
			const ScopedFd config(open("/dev/null", O_RDONLY | O_CLOEXEC));
			ok &= Expect(config.Valid() &&
			                 message::SendMessage(*channel,
			                                      {
			                                          .model_state = message::ModelState::kMissing,
			                                          .config_fd   = config.Get(),
			                                      }),
			             "validated channel pins the socket after the original fd closes");
			const auto received = message::ReceiveMessage(second.Get());
			ok &= Expect(received.status == message::ReceiveStatus::kMessage &&
			                 received.model_state == message::ModelState::kMissing &&
			                 received.config.Valid(),
			             "typed send preserves the descriptor protocol");
		}
		return ok;
	}

}  // namespace

auto main() -> int {
	const auto     invalid = ValidateHelperChannel(-1);
	bool           ok      = Expect(!invalid && invalid.error() == HelperChannelError::kUnavailable,
	                                "invalid fd cannot produce a channel");
	const ScopedFd ordinary(open("/dev/null", O_RDONLY | O_CLOEXEC));
	const auto     regular = ValidateHelperChannel(ordinary.Get());
	ok &= Expect(ordinary.Valid() && !regular && regular.error() == HelperChannelError::kWrongType,
	             "non-socket fd cannot produce a channel");
	ok &= CheckSocketTypes();
	return ok ? 0 : 1;
}
