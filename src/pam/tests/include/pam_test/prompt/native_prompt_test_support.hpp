#pragma once

#include "base/bit_flags.hpp"
#include "module/caller_thread.hpp"
#include "prompt/native_prompt_conversation.hpp"
#include "support/eintr.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

namespace howdy::test {
	// A symlink to `target` inside a private temporary directory (outside /dev).
	class TtySymlink {
	public:
		auto Create(const char *target) -> const char * {
			const auto created = howdy::test::CreateTempDirectory("howdy-pam-tty-link-");
			if (!created.has_value()) {
				return nullptr;
			}
			directory_.emplace(*created);
			link_ = (*created / "tty").string();
			if (symlink(target, link_.c_str()) != 0) {
				link_.clear();
				return nullptr;
			}
			return link_.c_str();
		}

		[[nodiscard]] auto Path() const -> const std::string & {
			return link_;
		}

	private:
		std::optional<TemporaryDirectory> directory_;
		std::string                       link_;
	};
}  // namespace howdy::test

class NativePromptConversationTestAccess {
public:
	using ScopedFd = howdy::test::ScopedFd;

	struct Descriptors {
		ScopedFd tty_fd;
		ScopedFd abort_read_fd;
		ScopedFd abort_write_fd;
	};

	struct Operations {
		void *context                                                = nullptr;
		int (*poll_prompt)(void *, struct pollfd *, nfds_t, int)     = nullptr;
		ssize_t (*read_prompt)(void *, int, void *, std::size_t)     = nullptr;
		int (*restore_terminal)(void *, int, const struct termios *) = nullptr;
		bool (*in_foreground)(void *, const ScopedFd &)              = nullptr;
		void (*post_message)(void *)                                 = nullptr;
		int (*set_pam_item)(void *, const howdy::pam::CallerThreadToken &, pam_handle_t *, int,
		                    const void *)                            = nullptr;
	};

	static auto Create(Descriptors descriptors) -> std::unique_ptr<NativePromptConversation> {
		return Create(std::move(descriptors), Operations{});
	}

	static auto Create(Descriptors descriptors, Operations operations)
	    -> std::unique_ptr<NativePromptConversation> {
		auto const production = NativePromptConversation::ProductionOperations();
		NativePromptConversation::Operations const injected{
		    .context = operations.context,
		    .poll_prompt =
		        operations.poll_prompt != nullptr ? operations.poll_prompt : production.poll_prompt,
		    .read_prompt =
		        operations.read_prompt != nullptr ? operations.read_prompt : production.read_prompt,
		    .restore_terminal = operations.restore_terminal != nullptr
			                        ? operations.restore_terminal
			                        : production.restore_terminal,
		    .in_foreground    = operations.in_foreground != nullptr ? operations.in_foreground
			                                                        : production.in_foreground,
		    .post_message     = operations.post_message != nullptr ? operations.post_message
			                                                       : production.post_message,
		    .set_pam_item     = operations.set_pam_item != nullptr ? operations.set_pam_item
			                                                       : production.set_pam_item,
		};
		return std::unique_ptr<NativePromptConversation>(new NativePromptConversation(
		    nullptr, {}, true,
		    {
		        .tty_fd         = std::move(descriptors.tty_fd),
		        .abort_read_fd  = std::move(descriptors.abort_read_fd),
		        .abort_write_fd = std::move(descriptors.abort_write_fd),
		    },
		    injected));
	}

	static auto Dispatch(int num_msg, const struct pam_message **messages,
	                     struct pam_response **response, void *appdata_ptr) -> int {
		auto const *conversation = static_cast<NativePromptConversation *>(appdata_ptr);
		return NativePromptConversation::Dispatch(
		    num_msg, messages, response,
		    conversation == nullptr ? nullptr : conversation->dispatch_context_.get());
	}

	static auto PromptInput(NativePromptConversation &conversation,
	                        const struct pam_message &message, char **response, bool hide_input)
	    -> int {
		return conversation.PromptInput(message, response, hide_input);
	}

	[[nodiscard]] static auto TerminalRestoreFailed(const NativePromptConversation &conversation)
	    -> bool {
		return conversation.terminal_restore_failed_.load();
	}

	static void ReplaceDescriptors(NativePromptConversation &conversation,
	                               Descriptors               descriptors) {
		conversation.tty_fd_     = std::move(descriptors.tty_fd);
		conversation.abort_pipe_ = {
		    .read  = std::move(descriptors.abort_read_fd),
		    .write = std::move(descriptors.abort_write_fd),
		};
	}

	static void CloseAbortWriteFd(NativePromptConversation &conversation) {
		conversation.abort_pipe_.write.Reset();
	}

	static void SetInstalled(NativePromptConversation &conversation, bool installed) {
		conversation.installed_ = installed;
	}

	static void SetPamHandle(NativePromptConversation &conversation, pam_handle_t *pamh) {
		conversation.pamh_ = pamh;
	}

	static auto OverrideConversation(const NativePromptConversation &conversation)
	    -> struct pam_conv {
		return conversation.override_conv_;

	}

	[[nodiscard]] static auto
	Installed(const NativePromptConversation &conversation) -> bool {
		return conversation.installed_;
	}

	[[nodiscard]] static auto TtyFd(const NativePromptConversation &conversation) -> int {
		return conversation.tty_fd_.Get();
	}

	[[nodiscard]] static auto AbortReadFd(const NativePromptConversation &conversation) -> int {
		return conversation.abort_pipe_.read.Get();
	}

	[[nodiscard]] static auto AbortWriteFd(const NativePromptConversation &conversation) -> int {
		return conversation.abort_pipe_.write.Get();
	}
};

using ScopedFd = howdy::test::ScopedFd;

constexpr auto TerminalDeviceUnavailable(int error) -> bool {
	return error == ENOENT || error == ENODEV || error == ENXIO || error == EACCES ||
	       error == EPERM;
}

struct PtyOpenResult {
	int  error       = 0;
	bool unavailable = false;
};

inline auto TryOpenPtyPair(ScopedFd *master_fd, ScopedFd *slave_fd) -> PtyOpenResult {
	master_fd->Reset(posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC));
	if (!master_fd->Valid()) {
		return {.error = errno, .unavailable = TerminalDeviceUnavailable(errno)};
	}
	if (grantpt(master_fd->Get()) != 0 || unlockpt(master_fd->Get()) != 0) {
		return {.error = errno};
	}
	const char *slave_name = ptsname(master_fd->Get());
	if (slave_name == nullptr) {
		return {.error = errno};
	}
	slave_fd->Reset(open(slave_name, O_RDWR | O_NOCTTY | O_CLOEXEC));
	if (!slave_fd->Valid()) {
		return {.error = errno, .unavailable = TerminalDeviceUnavailable(errno)};
	}
	return {};
}

inline auto OpenPtyPair(ScopedFd *master_fd, ScopedFd *slave_fd) -> bool {
	return TryOpenPtyPair(master_fd, slave_fd).error == 0;
}

inline auto OpenPipe(std::array<ScopedFd, 2> *fds) -> bool {
	std::array<int, 2> raw_fds{{-1, -1}};
	if (pipe2(raw_fds.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
		return false;
	}
	(*fds).at(0).Reset(raw_fds.at(0));
	(*fds).at(1).Reset(raw_fds.at(1));
	return true;
}

inline constexpr int kPromptReadTimeoutMs = 1000;

struct ReadBuffer {
	char       *data = nullptr;
	std::size_t size = 0;
};

inline auto ReadWithTimeout(int fd, ReadBuffer buffer, int timeout_ms) -> ssize_t {
	struct pollfd poll_fd{.fd = fd, .events = POLLIN, .revents = 0};

	const int poll_result = howdy::native::RetryOnEintr([&] -> int {
		return poll(&poll_fd, 1, timeout_ms);
	});
	if (poll_result == 0) {
		return 0;
	}
	if (poll_result < 0 || !howdy::native::HasAnyBits(poll_fd.revents, POLLIN)) {
		return -1;
	}
	return howdy::native::RetryOnEintr([&] -> ssize_t {
		return read(fd, buffer.data, buffer.size);
	});
}

inline auto CreateConversation(NativePromptConversationTestAccess::Descriptors descriptors,
                               NativePromptConversationTestAccess::Operations  operations = {})
    -> std::unique_ptr<NativePromptConversation> {
	return NativePromptConversationTestAccess::Create(std::move(descriptors), operations);
}

struct InputOperationContext {
	NativePromptConversation *conversation        = nullptr;
	int                       poll_eintr_count    = 0;
	int                       read_eintr_count    = 0;
	int                       read_zero_count     = 0;
	int                       read_eagain_count   = 0;
	int                       restore_eintr_count = 0;
	int                       restore_calls       = 0;
	int                       foreground_lost_at  = 0;
	bool                      abort_on_poll       = false;
	bool                      abort_on_read       = false;
	bool                      throw_on_poll       = false;
	bool                      restore_failure     = false;
};

inline auto InjectedPoll(void *context, struct pollfd *fds, nfds_t count, int timeout) -> int {
	auto &operations = *static_cast<InputOperationContext *>(context);
	if (operations.throw_on_poll) {
		throw std::runtime_error("simulated poll exception");
	}
	if (operations.poll_eintr_count > 0) {
		--operations.poll_eintr_count;
		if (operations.abort_on_poll) {
			operations.conversation->RequestAbort();
		}
		errno = EINTR;
		return -1;
	}
	return poll(fds, count, timeout);
}

inline auto InjectedRead(void *context, int fd, void *buffer, std::size_t count) -> ssize_t {
	auto &operations = *static_cast<InputOperationContext *>(context);
	if (operations.read_eintr_count > 0) {
		--operations.read_eintr_count;
		if (operations.abort_on_read) {
			operations.conversation->RequestAbort();
		}
		errno = EINTR;
		return -1;
	}
	if (operations.read_eagain_count > 0) {
		--operations.read_eagain_count;
		if (operations.abort_on_read) {
			operations.conversation->RequestAbort();
		}
		errno = EAGAIN;
		return -1;
	}
	if (operations.read_zero_count > 0) {
		--operations.read_zero_count;
		return 0;
	}
	return read(fd, buffer, count);
}

inline auto InjectedRestore(void *context, int fd, const struct termios *termios) -> int {
	auto &operations = *static_cast<InputOperationContext *>(context);
	++operations.restore_calls;
	if (operations.restore_eintr_count > 0) {
		--operations.restore_eintr_count;
		errno = EINTR;
		return -1;
	}
	if (operations.restore_failure) {
		errno = EIO;
		return -1;
	}
	return tcsetattr(fd, TCSANOW, termios);
}

// OpenPtyPair uses O_NOCTTY, so model foreground changes at the interrupted restore.
inline auto InjectedForegroundTty(void *context, const howdy::test::ScopedFd & /*tty*/) -> bool {
	const auto &operations = *static_cast<InputOperationContext *>(context);
	return operations.foreground_lost_at == 0 ||
	       operations.restore_calls < operations.foreground_lost_at;
}

inline void NativePromptInputInjectedPostMessage(void * /*context*/) {}

inline auto CreateInputConversation(NativePromptConversationTestAccess::Descriptors descriptors,
                                    InputOperationContext *operations = nullptr)
    -> std::unique_ptr<NativePromptConversation> {
	auto conversation = CreateConversation(
	    std::move(descriptors), operations == nullptr
	                                ? NativePromptConversationTestAccess::Operations{}
	                                : NativePromptConversationTestAccess::Operations{
	                                      .context          = operations,
	                                      .poll_prompt      = InjectedPoll,
	                                      .read_prompt      = InjectedRead,
	                                      .restore_terminal = InjectedRestore,
	                                      .in_foreground    = InjectedForegroundTty,
	                                      .post_message     = NativePromptInputInjectedPostMessage,
	                                  });
	if (operations != nullptr) {
		operations->conversation = conversation.get();
	}
	return conversation;
}
