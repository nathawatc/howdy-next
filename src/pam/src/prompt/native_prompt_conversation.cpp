#include "prompt/native_prompt_conversation.hpp"

#include "base/bit_flags.hpp"
#include "conversation_restore/internal.hpp"
#include "module/caller_thread.hpp"
#include "prompt/conversation_response.hpp"
#include "prompt/conversation_restore.hpp"
#include "prompt/internal_fd.hpp"
#include "prompt/native_prompt_input.hpp"
#include "support/eintr.hpp"
#include "support/scoped_fd.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include <sys/ioctl.h>
#include <sys/poll.h>
#include <sys/stat.h>
#include <sys/syslog.h>
#include <sys/sysmacros.h>
#include <sys/types.h>

namespace {

	constexpr int kAbortPollTimeoutMs = 100;

	auto ProductionPoll(void * /*context*/, struct pollfd *fds, nfds_t count, int timeout) -> int {
		return poll(fds, count, timeout);
	}

	auto ProductionRead(void * /*context*/, int fd, void *buffer, std::size_t count) -> ssize_t {
		return read(fd, buffer, count);
	}

	auto ProductionRestoreTerminal(void * /*context*/, int fd, const struct termios *termios)
	    -> int {
		return tcsetattr(fd, TCSANOW, termios);
	}

	void ProductionPostMessage(void * /*context*/) {}

	auto ProductionSetPamItem(void * /*context*/, const howdy::pam::CallerThreadToken &token,
	                          pam_handle_t *pamh, int item_type, const void *item) -> int {
		return token.Check() ? pam_set_item(pamh, item_type, item) : PAM_SYSTEM_ERR;
	}

	auto DescriptorIsForegroundTty(int fd) noexcept -> bool {
		if (fd < 0 || isatty(fd) == 0) {
			return false;
		}
		const auto foreground_group = tcgetpgrp(fd);
		return foreground_group >= 0 && foreground_group == getpgrp();
	}

	auto IsKnownTtyAliasPath(std::string_view path) noexcept -> bool {
		return path == "/dev/tty" || path == "/dev/tty0" || path == "/dev/console";
	}

#ifdef TIOCGDEV
	auto TiocgdevMatchesTarget(unsigned int                 tiocgdev_device,
	                           const NativePromptTtyTarget &target) noexcept -> bool {
		constexpr unsigned int major_shift      = 8U;
		constexpr unsigned int major_mask       = 0xfffU;
		constexpr unsigned int minor_low_mask   = 0xffU;
		constexpr unsigned int minor_high_shift = 12U;
		constexpr unsigned int minor_high_mask  = ~0xffU;
		const unsigned int     resolved_major   = (tiocgdev_device >> major_shift) & major_mask;
		const unsigned int     resolved_minor =
		    (tiocgdev_device & minor_low_mask) |
		    ((tiocgdev_device >> minor_high_shift) & minor_high_mask);
		return major(target.rdevice) == resolved_major && minor(target.rdevice) == resolved_minor;
	}
#endif

	auto StdioDescriptorMatchesTarget(int fd, const NativePromptTtyTarget &target) noexcept
	    -> bool {
		if (!DescriptorIsForegroundTty(fd)) {
			return false;
		}
		struct stat descriptor_stat{};
		if (fstat(fd, &descriptor_stat) != 0 || !S_ISCHR(descriptor_stat.st_mode)) {
			return false;
		}
		if (descriptor_stat.st_rdev == target.rdevice || IsKnownTtyAliasPath(target.path)) {
			return true;
		}
#ifdef TIOCGDEV
		unsigned int descriptor_device = 0;
		return ioctl(fd, TIOCGDEV, &descriptor_device) == 0 &&
		       TiocgdevMatchesTarget(descriptor_device, target);
#else
		return false;
#endif
	}

	auto OpenTtyFd(const howdy::pam::CallerThreadToken &token, pam_handle_t *pamh)
	    -> howdy::native::ScopedFd {
		const void *tty_item = nullptr;
		if (!token.Check() || pam_get_item(pamh, PAM_TTY, &tty_item) != PAM_SUCCESS ||
		    tty_item == nullptr) {
			return {};
		}

		// Require a foreground stdio TTY before resolving or opening PAM_TTY so a non-interactive
		// host never touches arbitrary /dev/* character devices O_RDWR.
		if (!std::ranges::any_of(std::array{STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO},
		                         DescriptorIsForegroundTty)) {
			return {};
		}

		const auto target = ResolveNativePromptTty(static_cast<const char *>(tty_item));
		if (!target.has_value() ||
		    !NativePromptTtyMatchesForegroundStdio(*target, {
		                                                        .input  = STDIN_FILENO,
		                                                        .output = STDOUT_FILENO,
		                                                        .error  = STDERR_FILENO,
		                                                    })) {
			return {};
		}

		auto tty_fd = howdy::pam::detail::NormalizeInternalFd(
		    howdy::pam::detail::ScopedFd(howdy::native::RetryOnEintr([&] -> int {
			    return open(target->path.c_str(),
				            O_RDWR | O_CLOEXEC | O_NOCTTY | O_NONBLOCK | O_NOFOLLOW);
		    })));
		if (!tty_fd.Valid()) {
			return {};
		}

		// O_NOFOLLOW covers only the last component; confirm the descriptor is the approved
		// character device so a swapped parent directory cannot redirect the open. Not covered by
		// tests: forcing a mismatch would need a race seam between resolve and open.
		struct stat opened{};
		if (fstat(tty_fd.Get(), &opened) != 0 || !S_ISCHR(opened.st_mode) ||
		    opened.st_dev != target->device || opened.st_ino != target->inode ||
		    opened.st_rdev != target->rdevice) {
			return {};
		}

		if (!NativePromptTerminalIsInteractive({
		        .tty    = tty_fd.Get(),
		        .input  = STDIN_FILENO,
		        .output = STDOUT_FILENO,
		        .error  = STDERR_FILENO,
		    })) {
			return {};
		}
		return tty_fd;
	}

	// The tty is O_NONBLOCK (so a stolen byte cannot park read() past an abort); wait for output
	// room instead of failing the prompt on EAGAIN, but give up once an abort is requested (^S
	// can stop output indefinitely).
	auto WriteAll(int fd, std::string_view text, const std::atomic<bool> &abort_requested) -> bool {
		while (!text.empty()) {
			const ssize_t written = howdy::native::RetryOnEintr([&] -> ssize_t {
				return write(fd, text.data(), text.size());
			});
			if (written > 0) {
				text.remove_prefix(static_cast<std::size_t>(written));
				continue;
			}
			if (written == 0 || (errno != EAGAIN && errno != EWOULDBLOCK) ||
			    abort_requested.load()) {
				return false;
			}
			struct pollfd out{.fd = fd, .events = POLLOUT, .revents = 0};
			if (howdy::native::RetryOnEintr([&] -> int {
				    return poll(&out, 1, kAbortPollTimeoutMs);
			    }) < 0) {
				return false;
			}
		}
		return true;
	}

	auto PromptTermios(const termios &original_termios, bool hide_input) -> termios {
		// Canonical mode leaves line editing (erase, kill, word erase, EOF, IUTF8) to the kernel
		// with the user's stty characters, as getpass-style prompts do. ICRNL, IEXTEN and
		// OPOST/ONLCR are forced so a raw-mode caller gets the same Enter, editing and output.
		// ISIG stays off so ^C cannot kill the caller with the terminal unrestored; VEOL/VEOL2 end
		// the line on ^C and ^Z so ProcessCharacter aborts at once. Literal next is off, so every
		// '\n' ends a line and no signal character can hide in the password.
		struct termios prompt_termios = original_termios;
		prompt_termios.c_iflag |= ICRNL;
		prompt_termios.c_iflag &= static_cast<tcflag_t>(~INLCR);
		prompt_termios.c_iflag &= static_cast<tcflag_t>(~IGNCR);
		prompt_termios.c_oflag |= OPOST;
		prompt_termios.c_oflag |= ONLCR;
		prompt_termios.c_lflag |= ICANON;
		prompt_termios.c_lflag |= IEXTEN;
		prompt_termios.c_lflag &= static_cast<tcflag_t>(~ISIG);
		prompt_termios.c_cc[VLNEXT] = _POSIX_VDISABLE;
		// shortcut: ^\ has no slot left and aborts only on Enter, and a user-set eol/eol2 is
		// replaced while the prompt is shown; fine while both are rare.
		prompt_termios.c_cc[VEOL]  = original_termios.c_cc[VINTR];
		prompt_termios.c_cc[VEOL2] = original_termios.c_cc[VSUSP];
		if (hide_input) {
			prompt_termios.c_lflag &= static_cast<tcflag_t>(~ECHO);
			prompt_termios.c_lflag &= static_cast<tcflag_t>(~ECHONL);
		} else {
			prompt_termios.c_lflag |= ECHO;
		}
		return prompt_termios;
	}

	// One read() into this holds a whole line: n_tty caps a canonical line at N_TTY_BUF_SIZE.
	// Erased on every exit path, exceptions included.
	class TtyLine {
	public:
		TtyLine()                                    = default;
		TtyLine(const TtyLine &)                     = delete;
		auto operator=(const TtyLine &) -> TtyLine & = delete;
		TtyLine(TtyLine &&)                          = delete;
		auto operator=(TtyLine &&) -> TtyLine &      = delete;

		~TtyLine() {
			explicit_bzero(bytes_.data(), bytes_.size());
		}

		[[nodiscard]] auto Bytes() -> std::span<char> {
			return bytes_;
		}

	private:
		std::array<char, 4096> bytes_{};
	};

	void DrainAbortPipe(int fd) {
		std::array<char, 32> buffer{};
		while (howdy::native::RetryOnEintr([&] -> ssize_t {
			       return read(fd, buffer.data(), buffer.size());
		       }) > 0) {
		}
	}

	auto SameTerminalIdentity([[maybe_unused]] int target_fd, const struct stat &target_stat,
	                          int descriptor_fd) -> bool {
		struct stat descriptor_stat{};
		if (fstat(descriptor_fd, &descriptor_stat) != 0 || !S_ISCHR(descriptor_stat.st_mode)) {
			return false;
		}
		if (descriptor_stat.st_rdev == target_stat.st_rdev) {
			return true;
		}

#ifdef TIOCGDEV
		unsigned int target_device     = 0;
		unsigned int descriptor_device = 0;
		if (ioctl(target_fd, TIOCGDEV, &target_device) == 0 &&
		    ioctl(descriptor_fd, TIOCGDEV, &descriptor_device) == 0) {
			return target_device == descriptor_device;
		}
#endif
		return false;
	}

}  // namespace

auto ResolveNativePromptTty(std::string_view pam_tty) -> std::optional<NativePromptTtyTarget> {
	if (pam_tty.empty() || pam_tty.contains('\0')) {
		return std::nullopt;
	}
	auto path = std::string(pam_tty);
	if (path.front() != '/') {
		path = "/dev/" + path;
	}

	// Resolve symlinks and ".." so PAM_TTY cannot steer the open outside /dev.
	std::error_code ec;
	const auto      canonical_path = std::filesystem::canonical(path, ec);
	if (ec) {
		return std::nullopt;
	}
	const std::string canonical_string = canonical_path.string();
	if (!canonical_string.starts_with("/dev/")) {
		return std::nullopt;
	}

	// /dev also holds world-writable directories (shm, mqueue); never open anything but a
	// character device.
	struct stat metadata{};
	if (stat(canonical_string.c_str(), &metadata) != 0 || !S_ISCHR(metadata.st_mode)) {
		return std::nullopt;
	}
	return NativePromptTtyTarget{
	    .path    = canonical_string,
	    .device  = metadata.st_dev,
	    .inode   = metadata.st_ino,
	    .rdevice = metadata.st_rdev,
	};
}

auto NativePromptTtyMatchesForegroundStdio(const NativePromptTtyTarget  &target,
                                           const NativeStdioDescriptors &stdio) -> bool {
	if (target.path.empty()) {
		return false;
	}
	return std::ranges::any_of(std::array{stdio.input, stdio.output, stdio.error},
	                           [&target](const int fd) -> bool {
		                           return StdioDescriptorMatchesTarget(fd, target);
	                           });
}

auto NativePromptTerminalIsInteractive(const NativeTerminalDescriptors &descriptors) -> bool {
	if (descriptors.tty < 0 || isatty(descriptors.tty) == 0) {
		return false;
	}

	struct stat tty_stat{};
	if (fstat(descriptors.tty, &tty_stat) != 0 || !S_ISCHR(tty_stat.st_mode)) {
		return false;
	}

	const auto foreground_group = tcgetpgrp(descriptors.tty);
	if (foreground_group < 0 || foreground_group != getpgrp()) {
		return false;
	}

	// Native prompt owns PAM_TTY for input and output. Require at least one standard
	// descriptor to identify that same foreground terminal; any others may be redirected.
	return std::ranges::any_of(std::array{descriptors.input, descriptors.output, descriptors.error},
	                           [descriptors, &tty_stat](const int fd) -> bool {
		                           return fd >= 0 && isatty(fd) != 0 &&
								          SameTerminalIdentity(descriptors.tty, tty_stat, fd);
	                           });
}

NativePromptConversation::NativePromptConversation(const howdy::pam::CallerThreadToken &token,
                                                   pam_handle_t                        *pamh)
    : pamh_(pamh)
    , dispatch_context_(std::make_unique<DispatchContext>())
    , override_conv_{.conv = Dispatch, .appdata_ptr = dispatch_context_.get()}
    , operations_(ProductionOperations()) {
	dispatch_context_->owner = this;
	const void *conv_ptr     = nullptr;
	if (!token.Check() || pam_get_item(pamh_, PAM_CONV, &conv_ptr) != PAM_SUCCESS ||
	    conv_ptr == nullptr) {
		return;
	}

	original_conv_     = *static_cast<const struct pam_conv *>(conv_ptr);
	has_original_conv_ = original_conv_.conv != nullptr;
	if (!has_original_conv_) {
		return;
	}

	tty_fd_ = OpenTtyFd(token, pamh_);
	if (!tty_fd_.Valid()) {
		return;
	}

	auto abort_pipe = howdy::pam::detail::CreateInternalPipe(O_CLOEXEC | O_NONBLOCK);
	if (!howdy::pam::detail::InternalPipeValid(abort_pipe)) {
		tty_fd_.Reset();
		return;
	}
	abort_pipe_ = std::move(abort_pipe);
}

auto NativePromptConversation::ProductionOperations() -> Operations {
	return {
	    .poll_prompt      = ProductionPoll,
	    .read_prompt      = ProductionRead,
	    .restore_terminal = ProductionRestoreTerminal,
	    .in_foreground    = [](void *, const howdy::native::ScopedFd &tty) -> bool {
		    return DescriptorIsForegroundTty(tty.Get());
	    },
	    .post_message = ProductionPostMessage,
	    .set_pam_item = ProductionSetPamItem,
	};
}

NativePromptConversation::NativePromptConversation(pam_handle_t   *pamh,
                                                   struct pam_conv original_conv,
                                                   bool has_original_conv, Descriptors descriptors,
                                                   Operations operations)
    : pamh_(pamh)
    , original_conv_(original_conv)
    , dispatch_context_(std::make_unique<DispatchContext>())
    , override_conv_{.conv = Dispatch, .appdata_ptr = dispatch_context_.get()}
    , has_original_conv_(has_original_conv)
    , tty_fd_(std::move(descriptors.tty_fd))
    , abort_pipe_{.read  = std::move(descriptors.abort_read_fd),
	              .write = std::move(descriptors.abort_write_fd),}
    , operations_(operations) {
	dispatch_context_->owner = this;
}

NativePromptConversation::~NativePromptConversation() {
	if (installed_ && dispatch_context_ != nullptr) {
		RetainUnsafeDispatchContext();
	}
}

void NativePromptConversation::RetainUnsafeDispatchContext() noexcept {
	if (dispatch_context_ == nullptr) {
		return;
	}
	dispatch_context_->fail_closed.store(true);
	dispatch_context_->owner = nullptr;
	if (!howdy::pam::QuarantineUnsafeCallbackContext(dispatch_context_)) {
		syslog(LOG_AUTHPRIV | LOG_CRIT,
		       "Native fail-closed callback context retained outside quarantine");
	}
}

auto NativePromptConversation::RestoreOriginal(const howdy::pam::CallerThreadToken &token) noexcept
    -> howdy::pam::ConversationRestoreResult {
	if (dispatch_context_ != nullptr && dispatch_context_->caller != std::this_thread::get_id()) {
		return howdy::pam::ConversationRestoreResult::kUnsafe;
	}
	return howdy::pam::RestorePamConversation(
	    token, pamh_, installed_, &original_conv_,
	    [this, &token](pam_handle_t *handle, int item_type, const void *item) noexcept -> int {
		    return operations_.set_pam_item == nullptr
		               ? PAM_SYSTEM_ERR
					   : operations_.set_pam_item(operations_.context, token, handle, item_type,
					                              item);
	    },
	    [this] noexcept -> void {
		    RetainUnsafeDispatchContext();
	    });
}

auto NativePromptConversation::Available() const -> bool {
	return has_original_conv_ && dispatch_context_ != nullptr &&
	       operations_.set_pam_item != nullptr && tty_fd_.Valid() && abort_pipe_.read.Valid() &&
	       abort_pipe_.write.Valid();
}

auto NativePromptConversation::Install(const howdy::pam::CallerThreadToken &token) -> int {
	if (!token.Check() || !Available() || dispatch_context_->caller != std::this_thread::get_id() ||
	    pamh_ == nullptr) {
		return PAM_SYSTEM_ERR;
	}

	const int pam_res =
	    operations_.set_pam_item(operations_.context, token, pamh_, PAM_CONV, &override_conv_);
	if (pam_res == PAM_SUCCESS) {
		installed_ = true;
	}
	return pam_res;
}

void NativePromptConversation::RequestAbort() {
	abort_requested_.store(true);
	if (!abort_pipe_.write.Valid()) {
		return;
	}

	constexpr char signal = 'x';
	(void)howdy::native::RetryOnEintr([&] -> ssize_t {
		return write(abort_pipe_.write.Get(), &signal, 1);
	});
}

[[nodiscard]] auto NativePromptConversation::TerminalRestoreFailed() const noexcept -> bool {
	return terminal_restore_failed_.load();
}

auto NativePromptConversation::Dispatch(int num_msg, const struct pam_message **msgm,
                                        struct pam_response **response, void *appdata_ptr) -> int {
	if (response != nullptr) {
		*response = nullptr;
	}

	try {
		auto const *context = static_cast<DispatchContext *>(appdata_ptr);
		if (context == nullptr || response == nullptr ||
		    context->caller != std::this_thread::get_id() || context->fail_closed.load() ||
		    context->owner == nullptr) {
			return PAM_CONV_ERR;
		}
		return context->owner->Handle(num_msg, msgm, response);
	} catch (const std::exception &error) {
		syslog(LOG_AUTHPRIV | LOG_ERR, "Unhandled C++ exception in native PAM conversation: %s",
		       error.what());
		if (response != nullptr) {
			howdy::pam::SecureFreeConversationResponses(response, num_msg);
		}
		return PAM_CONV_ERR;
	} catch (...) {
		syslog(LOG_AUTHPRIV | LOG_ERR,
		       "Unhandled non-standard exception in native PAM conversation");
		if (response != nullptr) {
			howdy::pam::SecureFreeConversationResponses(response, num_msg);
		}
		return PAM_CONV_ERR;
	}
}

auto NativePromptConversation::Handle(int num_msg, const struct pam_message **msgm,
                                      struct pam_response **response) -> int {
	if (num_msg <= 0 || msgm == nullptr || response == nullptr) {
		return PAM_CONV_ERR;
	}

	const auto               count = static_cast<std::size_t>(num_msg);
	std::vector<std::size_t> response_lengths(count, 0);
	auto                    *pam_responses =
	    static_cast<struct pam_response *>(std::calloc(count, sizeof(struct pam_response)));
	if (pam_responses == nullptr) {
		return PAM_BUF_ERR;
	}

	class ResponseCleanupGuard {
	public:
		ResponseCleanupGuard(struct pam_response     **responses,
		                     std::vector<std::size_t> *lengths) noexcept
		    : responses_(responses)
		    , lengths_(lengths) {}

		ResponseCleanupGuard(const ResponseCleanupGuard &)                     = delete;
		auto operator=(const ResponseCleanupGuard &) -> ResponseCleanupGuard & = delete;
		ResponseCleanupGuard(ResponseCleanupGuard &&)                          = delete;
		auto operator=(ResponseCleanupGuard &&) -> ResponseCleanupGuard &      = delete;

		void Release() noexcept {
			responses_ = nullptr;
		}

		~ResponseCleanupGuard() {
			if (responses_ != nullptr && *responses_ != nullptr && lengths_ != nullptr) {
				howdy::pam::SecureFreeConversationResponses(responses_, *lengths_);
			}
		}

	private:
		struct pam_response     **responses_ = nullptr;
		std::vector<std::size_t> *lengths_   = nullptr;
	} cleanup_guard{&pam_responses, &response_lengths};

	const auto messages  = std::span(msgm, count);
	auto const responses = std::span(pam_responses, count);
	for (auto &&[message_ptr, current_response, current_length] :
	     std::views::zip(messages, responses, response_lengths)) {
		if (message_ptr == nullptr) {
			return PAM_CONV_ERR;
		}

		const struct pam_message &message = *message_ptr;
		int                       result  = PAM_SUCCESS;
		switch (message.msg_style) {
			case PAM_PROMPT_ECHO_OFF:
				result = PromptInput(message, &current_response.resp, true, &current_length);
				break;
			case PAM_PROMPT_ECHO_ON:
				result = PromptInput(message, &current_response.resp, false, &current_length);
				break;
			case PAM_TEXT_INFO:
			case PAM_ERROR_MSG:
				result = WriteMessageLine(message);
				break;
			default:
				result = PAM_CONV_ERR;
				break;
		}

		if (operations_.post_message != nullptr) {
			operations_.post_message(operations_.context);
		}

		if (result == PAM_SUCCESS) {
			continue;
		}

		return result;
	}

	*response = pam_responses;
	cleanup_guard.Release();
	return PAM_SUCCESS;
}

auto NativePromptConversation::WriteMessageLine(const struct pam_message &message) const -> int {
	if (!tty_fd_.Valid()) {
		return PAM_CONV_ERR;
	}

	std::string text = message.msg == nullptr ? "" : message.msg;
	text += '\n';
	if (!WriteAll(tty_fd_.Get(), text, abort_requested_)) {
		return PAM_CONV_ERR;
	}
	return PAM_SUCCESS;
}

auto NativePromptConversation::RestorePromptTerminal(const struct termios &original_termios) const
    -> bool {
	// Foreground ownership can change between the check and tcsetattr, causing another SIGTTOU.
	constexpr int max_attempts = 3;
	for (int attempt = 0; attempt < max_attempts; ++attempt) {
		if (attempt != 0 && !operations_.in_foreground(operations_.context, tty_fd_)) {
			return false;
		}
		if (operations_.restore_terminal(operations_.context, tty_fd_.Get(), &original_termios) ==
		    0) {
			return true;
		}
		if (errno != EINTR) {
			return false;
		}
	}
	return false;
}

auto NativePromptConversation::PollPrompt(std::array<struct pollfd, 2> &fds) const -> int {
	return operations_.poll_prompt(operations_.context, fds.data(), fds.size(),
	                               kAbortPollTimeoutMs);
}

auto NativePromptConversation::ReadPromptChunk(std::span<char> buffer) const -> ssize_t {
	return operations_.read_prompt(operations_.context, tty_fd_.Get(), buffer.data(),
	                               buffer.size());
}

auto NativePromptConversation::PollPromptState(std::array<struct pollfd, 2> &fds)
    -> PromptIoResult {
	const int poll_result = PollPrompt(fds);
	if (poll_result < 0) {
		return errno == EINTR && !abort_requested_.load() ? PromptIoResult::kRetry
		                                                  : PromptIoResult::kAbort;
	}
	if (abort_requested_.load()) {
		DrainAbortPipe(abort_pipe_.read.Get());
		return PromptIoResult::kAbort;
	}
	const auto    &tty_poll          = fds.front();
	const auto    &abort_poll        = fds.back();
	constexpr auto fd_failure_events = howdy::native::CombineBits(POLLHUP, POLLERR, POLLNVAL);
	if (howdy::native::HasAnyBits(tty_poll.revents, fd_failure_events) ||
	    howdy::native::HasAnyBits(abort_poll.revents, fd_failure_events)) {
		return PromptIoResult::kAbort;
	}
	if (howdy::native::HasAnyBits(abort_poll.revents, POLLIN)) {
		DrainAbortPipe(abort_pipe_.read.Get());
		return PromptIoResult::kAbort;
	}
	return poll_result == 0 || !howdy::native::HasAnyBits(tty_poll.revents, POLLIN)
	           ? PromptIoResult::kRetry
			   : PromptIoResult::kReady;
}

auto NativePromptConversation::ReadPromptState(std::span<char> buffer, std::size_t *count)
    -> PromptIoResult {
	const ssize_t bytes_read = ReadPromptChunk(buffer);
	if (bytes_read < 0) {
		// EAGAIN: another reader took the line after poll(); go back to poll() so abort is seen.
		const bool transient = errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
		return transient && !abort_requested_.load() ? PromptIoResult::kRetry
		                                             : PromptIoResult::kAbort;
	}
	// Canonical mode: 0 is EOF (^D on an empty line) or hangup, as for getpass().
	if (bytes_read == 0) {
		return PromptIoResult::kAbort;
	}
	*count = static_cast<std::size_t>(bytes_read);
	return PromptIoResult::kReady;
}

auto NativePromptConversation::WaitForPromptInput(std::span<char> buffer, std::size_t *count)
    -> PromptIoResult {
	std::array<struct pollfd, 2> fds{
	    {
	        {.fd = tty_fd_.Get(), .events = POLLIN, .revents = 0},
	        {.fd = abort_pipe_.read.Get(), .events = POLLIN, .revents = 0},
	    },
	};
	while (true) {
		const auto poll_result = PollPromptState(fds);
		if (poll_result == PromptIoResult::kAbort) {
			return poll_result;
		}
		if (poll_result == PromptIoResult::kRetry) {
			continue;
		}
		const auto read_result = ReadPromptState(buffer, count);
		if (read_result != PromptIoResult::kRetry) {
			return read_result;
		}
	}
}

auto NativePromptConversation::ReadPromptPassword(
    const struct termios &terminal, howdy::pam::native_prompt_input::SensitiveBuffer &password,
    bool &response_too_long) -> bool {
	// One read() takes the whole line; reading byte by byte would see a mid-line EOF marker as
	// end of file on pre-5.12 kernels.
	TtyLine line;
	while (true) {
		std::size_t count = 0;
		if (WaitForPromptInput(line.Bytes(), &count) == PromptIoResult::kAbort) {
			return false;
		}

		// shortcut: a raw-mode caller's typeahead arrives as one pushed line; bytes after a '\r'
		// in it are discarded and an echo-on prompt then lacks its newline. Rare; fail-safe.
		for (const char ch : line.Bytes().first(count)) {
			const auto character_result = howdy::pam::native_prompt_input::ProcessCharacter(
			    ch, terminal, password, response_too_long);
			if (character_result == howdy::pam::native_prompt_input::CharacterResult::kComplete) {
				return true;
			}
			if (character_result == howdy::pam::native_prompt_input::CharacterResult::kAbort) {
				return false;
			}
		}
	}
}

auto NativePromptConversation::PromptInput(const struct pam_message &message, char **response,
                                           bool hide_input, std::size_t *response_length) -> int {
	if (response == nullptr || !tty_fd_.Valid() || abort_requested_.load()) {
		return PAM_CONV_ERR;
	}
	if (response_length != nullptr) {
		*response_length = 0;
	}

	struct termios original_termios{};
	if (howdy::native::RetryOnEintr([&] -> int {
		    return tcgetattr(tty_fd_.Get(), &original_termios);
	    }) != 0) {
		return PAM_CONV_ERR;
	}

	const struct termios prompt_termios = PromptTermios(original_termios, hide_input);
	// Not retried on EINTR: from a background process group the kernel raises SIGTTOU and fails
	// with EINTR on every call when the application's handler lacks SA_RESTART, so a retry loop
	// would spin where neither an abort request nor the timeout is seen.
	if (tcsetattr(tty_fd_.Get(), TCSANOW, &prompt_termios) != 0) {
		return PAM_CONV_ERR;
	}

	class PromptTerminalGuard {
	public:
		PromptTerminalGuard(NativePromptConversation *owner, const struct termios *original,
		                    bool echo) noexcept
		    : owner_(owner)
		    , original_(original)
		    , echo_(echo) {}

		PromptTerminalGuard(const PromptTerminalGuard &)                     = delete;
		auto operator=(const PromptTerminalGuard &) -> PromptTerminalGuard & = delete;
		PromptTerminalGuard(PromptTerminalGuard &&)                          = delete;
		auto operator=(PromptTerminalGuard &&) -> PromptTerminalGuard &      = delete;

		void MarkPromptShown() noexcept {
			prompt_shown_ = true;
		}

		void MarkLineRead() noexcept {
			line_read_ = true;
		}

		[[nodiscard]] auto Restore() -> bool {
			if (owner_ == nullptr) {
				return true;
			}
			auto *owner = std::exchange(owner_, nullptr);
			// Drop a half-typed secret so it cannot reach the next reader of the terminal: before
			// the restore (a non-canonical original would make it readable) and after it (keys
			// typed in between). Typeahead is kept when the prompt was never shown. Single
			// attempts: tcflush raises SIGTTOU in the background just like the installing
			// tcsetattr.
			const bool discard_input = prompt_shown_ && !line_read_;
			if (discard_input) {
				(void)tcflush(owner->tty_fd_.Get(), TCIFLUSH);
			}
			// The kernel already echoed a completed echo-on line. Otherwise try once while
			// ONLCR is forced: waiting for output after Ctrl-S would delay restoring echo.
			if (!line_read_ || !echo_) {
				[[maybe_unused]] const auto written = write(owner->tty_fd_.Get(), "\n", 1);
			}
			const bool restored = owner->RestorePromptTerminal(*original_);
			if (!restored) {
				owner->terminal_restore_failed_.store(true);
			}
			if (discard_input) {
				(void)tcflush(owner->tty_fd_.Get(), TCIFLUSH);
			}
			return restored;
		}

		~PromptTerminalGuard() {
			(void)Restore();
		}

	private:
		NativePromptConversation *owner_        = nullptr;
		const struct termios     *original_     = nullptr;
		bool                      echo_         = false;
		bool                      prompt_shown_ = false;
		bool                      line_read_    = false;
	} terminal_guard{this, &original_termios, !hide_input};

	const std::string_view prompt_text = message.msg == nullptr ? "" : message.msg;
	if (!WriteAll(tty_fd_.Get(), prompt_text, abort_requested_)) {
		return PAM_CONV_ERR;
	}
	terminal_guard.MarkPromptShown();

	howdy::pam::native_prompt_input::SensitiveBuffer password;
	bool                                             response_too_long = false;
	if (!ReadPromptPassword(original_termios, password, response_too_long)) {
		return PAM_CONV_ERR;
	}
	terminal_guard.MarkLineRead();
	if (!terminal_guard.Restore() || response_too_long) {
		return PAM_CONV_ERR;
	}

	char *response_buffer = static_cast<char *>(std::calloc(password.Size() + 1, sizeof(char)));
	if (response_buffer == nullptr) {
		return PAM_BUF_ERR;
	}

	std::memcpy(response_buffer, password.Data(), password.Size());
	*response = response_buffer;
	if (response_length != nullptr) {
		*response_length = password.Size() + 1;
	}
	return PAM_SUCCESS;
}
